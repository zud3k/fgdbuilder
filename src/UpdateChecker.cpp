#include "UpdateChecker.h"
#include "Version.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSysInfo>
#include <QVersionNumber>

static const char *const ReleasesUrl = "https://api.github.com/repos/zud3k/fgdbuilder/releases/latest";
static const qint64 MaxResponseBytes = 2 * 1024 * 1024;

static QVersionNumber parseStableVersion(const QString &text) {
    static const QRegularExpression pattern("^v?(\\d+)\\.(\\d+)\\.(\\d+)$");
    QRegularExpressionMatch m = pattern.match(text.trimmed());
    if (!m.hasMatch()) return QVersionNumber();
    return QVersionNumber(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt());
}

UpdateChecker::UpdateChecker(QObject *parent) : QObject(parent) {
    m_network = new QNetworkAccessManager(this);
}

QNetworkRequest UpdateChecker::request(const QUrl &url) {
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, "FGDBuilder/" + appVersion());
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(30000);
    return req;
}

bool UpdateChecker::isTrustedUrl(const QUrl &url) {
    return url.isValid() && url.scheme() == "https" && url.host() == "github.com";
}

QString UpdateChecker::platformName() {
    const QString kernel = QSysInfo::kernelType();
    if (kernel == "winnt") return "windows";
    if (kernel == "linux") return "linux";
    return QString();
}

QString UpdateChecker::packageName(const QString &version) {
    const QString os = platformName();
    if (os.isEmpty()) return QString();
    const QString extension = os == "windows" ? "zip" : "tar.gz";
    return "fgdbuilder-" + version + "-" + os + "-" + QSysInfo::buildCpuArchitecture() + "." + extension;
}

QString UpdateChecker::packageExeName() {
    return platformName() == "windows" ? QString("fgdbuilder.exe") : QString("fgdbuilder");
}

QString UpdateChecker::checksumName() {
    return "SHA256SUMS";
}

void UpdateChecker::check() {
    if (m_reply) return;
    QNetworkRequest req = request(QUrl(ReleasesUrl));
    req.setRawHeader("Accept", "application/vnd.github+json");
    req.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    m_reply = m_network->get(req);
    connect(m_reply, &QNetworkReply::finished, this, &UpdateChecker::onFinished);
}

void UpdateChecker::onFinished() {
    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    reply->deleteLater();

    if (reply->error() != QNetworkReply::NoError) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 403 || status == 429) emit failed("GitHub is limiting requests from this network. Try again later.");
        else if (status == 404) emit failed("No stable release has been published yet.");
        else if (status > 0) emit failed(QString("GitHub answered with HTTP %1.").arg(status));
        else emit failed(reply->errorString());
        return;
    }

    const QByteArray body = reply->read(MaxResponseBytes + 1);
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
    if (body.size() > MaxResponseBytes || parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        emit failed("GitHub sent a response that could not be understood.");
        return;
    }

    const QJsonObject obj = doc.object();
    if (obj.value("draft").toBool() || obj.value("prerelease").toBool()) {
        emit upToDate();
        return;
    }
    const QString tag = obj.value("tag_name").toString();
    const QVersionNumber remote = parseStableVersion(tag);
    const QVersionNumber local = parseStableVersion(appVersion());
    if (remote.isNull() || local.isNull() || QVersionNumber::compare(remote, local) <= 0) {
        emit upToDate();
        return;
    }

    ReleaseInfo info;
    info.tag = tag;
    info.version = remote.toString();
    info.title = obj.value("name").toString();
    info.notes = obj.value("body").toString();
    info.pageUrl = QUrl(obj.value("html_url").toString());
    if (!isTrustedUrl(info.pageUrl)) info.pageUrl = QUrl("https://github.com/zud3k/fgdbuilder/releases");

    const QString wantedPackage = packageName(info.version);
    const QJsonArray assets = obj.value("assets").toArray();
    for (const QJsonValue &v : assets) {
        const QJsonObject asset = v.toObject();
        const QString name = asset.value("name").toString();
        const QUrl url(asset.value("browser_download_url").toString());
        if (!isTrustedUrl(url)) continue;
        if (!wantedPackage.isEmpty() && name == wantedPackage) {
            info.assetName = name;
            info.assetUrl = url;
            info.assetSize = static_cast<qint64>(asset.value("size").toDouble());
        } else if (name == checksumName()) {
            info.checksumUrl = url;
        }
    }
    emit updateAvailable(info);
}
