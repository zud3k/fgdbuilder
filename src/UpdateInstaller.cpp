#include "UpdateInstaller.h"
#include "ArchiveExtractor.h"
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QThread>
#include <QTimer>
#include <filesystem>
#include <memory>

static const qint64 MaxPackageBytes = 512LL * 1024 * 1024;
static const qint64 MaxChecksumBytes = 64 * 1024;
static const int CheckTimeoutMs = 30000;
static const int RenameAttempts = 5;
static const int RenameDelayMs = 200;

static QString g_pendingRestart;

static QString workDirFor(const QString &installDir) {
    return QDir(installDir).filePath(".fgdbuilder-update");
}

static bool renameFile(const QString &from, const QString &to) {
    const std::filesystem::path source = std::filesystem::u8path(from.toStdString());
    const std::filesystem::path target = std::filesystem::u8path(to.toStdString());
    for (int attempt = 0; attempt < RenameAttempts; ++attempt) {
        std::error_code ec;
        std::filesystem::rename(source, target, ec);
        if (!ec) return true;
        QThread::msleep(RenameDelayMs);
    }
    return false;
}

UpdateInstaller::UpdateInstaller(const ReleaseInfo &release, QObject *parent)
    : QObject(parent), m_release(release), m_hash(QCryptographicHash::Sha256) {
    m_network = new QNetworkAccessManager(this);
    m_installDir = QCoreApplication::applicationDirPath();
    m_exePath = QCoreApplication::applicationFilePath();
    m_workDir = workDirFor(m_installDir);
}

UpdateInstaller::~UpdateInstaller() {
    const bool unfinished = m_step != Step::Idle && m_step != Step::Done;
    m_cancelFlag = true;
    releaseResources();
    if (unfinished) removeWorkDir();
}

bool UpdateInstaller::canInstallHere(QString &reason) {
    if (!QFileInfo::exists(QCoreApplication::applicationFilePath())) {
        reason = "The location of the running program could not be determined.";
        return false;
    }
    const QString dir = QCoreApplication::applicationDirPath();
    QTemporaryFile probe(QDir(dir).filePath(".fgdbuilder-write-test-XXXXXX"));
    if (!probe.open()) {
        reason = "FGDBuilder cannot write to its own folder: " + QDir::toNativeSeparators(dir);
        return false;
    }
    return true;
}

void UpdateInstaller::cleanupLeftovers() {
    QDir leftovers(workDirFor(QCoreApplication::applicationDirPath()));
    if (leftovers.exists()) leftovers.removeRecursively();
}

void UpdateInstaller::launchPendingRestart() {
    if (g_pendingRestart.isEmpty()) return;
    const QString exe = g_pendingRestart;
    g_pendingRestart.clear();
    if (!QProcess::startDetached(exe, QStringList()))
        qWarning("Could not restart FGDBuilder: %s", qPrintable(exe));
}

void UpdateInstaller::start() {
    if (m_step != Step::Idle) return;
    m_cancelled = false;
    m_cancelFlag = false;
    removeWorkDir();
    if (!QDir().mkpath(m_workDir + "/payload")) {
        emit failed("Cannot create a working folder next to the program: " + QDir::toNativeSeparators(m_workDir));
        return;
    }
    m_step = Step::Checksums;
    emit stageChanged("Checking the release...");
    emit progress(0, 0);
    m_reply = m_network->get(UpdateChecker::request(m_release.checksumUrl));
    connect(m_reply, &QNetworkReply::finished, this, &UpdateInstaller::onChecksumsFinished);
}

void UpdateInstaller::cancel() {
    if (m_step == Step::Idle || m_step == Step::Done || m_cancelled) return;
    m_cancelled = true;
    m_cancelFlag = true;
    if (m_reply) {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(2000);
    }
    if (m_thread) return;
    finishCancel();
}

void UpdateInstaller::finishCancel() {
    releaseResources();
    removeWorkDir();
    m_step = Step::Idle;
    emit cancelled();
}

void UpdateInstaller::fail(const QString &message) {
    releaseResources();
    removeWorkDir();
    m_step = Step::Idle;
    emit failed(message);
}

void UpdateInstaller::releaseResources() {
    if (m_reply) {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (m_process) {
        m_process->disconnect(this);
        if (m_process->state() != QProcess::NotRunning) {
            m_process->kill();
            m_process->waitForFinished(2000);
        }
        m_process->deleteLater();
        m_process = nullptr;
    }
    if (m_processTimeout) {
        m_processTimeout->stop();
        m_processTimeout->deleteLater();
        m_processTimeout = nullptr;
    }
    if (m_thread) {
        m_thread->disconnect(this);
        m_thread->wait();
        delete m_thread;
        m_thread = nullptr;
    }
    if (m_file) {
        m_file->close();
        m_file.reset();
    }
}

void UpdateInstaller::removeWorkDir() {
    if (m_file) {
        m_file->close();
        m_file.reset();
    }
    QDir dir(m_workDir);
    if (dir.exists()) dir.removeRecursively();
}

void UpdateInstaller::onChecksumsFinished() {
    QNetworkReply *reply = m_reply;
    if (!reply) return;
    m_reply = nullptr;
    reply->deleteLater();
    if (m_cancelled) return;
    if (reply->error() != QNetworkReply::NoError) {
        fail("The checksum file could not be downloaded: " + reply->errorString());
        return;
    }
    const QByteArray body = reply->read(MaxChecksumBytes + 1);
    if (body.size() > MaxChecksumBytes) {
        fail("The checksum file is larger than expected.");
        return;
    }
    static const QRegularExpression line("^([0-9a-fA-F]{64})\\s+\\*?(\\S+)\\s*$");
    for (const QString &text : QString::fromUtf8(body).split('\n')) {
        QRegularExpressionMatch m = line.match(text.trimmed());
        if (m.hasMatch() && m.captured(2) == m_release.assetName) {
            m_expectedHash = m.captured(1).toLower().toLatin1();
            break;
        }
    }
    if (m_expectedHash.isEmpty()) {
        fail("The checksum file has no entry for " + m_release.assetName + ".");
        return;
    }
    startDownload();
}

void UpdateInstaller::startDownload() {
    m_step = Step::Download;
    m_archivePath = m_workDir + "/" + m_release.assetName;
    m_file = std::make_unique<QFile>(m_archivePath);
    if (!m_file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail("Cannot write the downloaded file: " + m_file->errorString());
        return;
    }
    m_hash.reset();
    m_received = 0;
    m_problem.clear();
    emit stageChanged("Downloading FGDBuilder " + m_release.version + "...");
    emit progress(0, m_release.assetSize);
    m_reply = m_network->get(UpdateChecker::request(m_release.assetUrl));
    connect(m_reply, &QNetworkReply::readyRead, this, &UpdateInstaller::onDownloadReadyRead);
    connect(m_reply, &QNetworkReply::finished, this, &UpdateInstaller::onDownloadFinished);
    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 done, qint64 total) {
        emit progress(done, total > 0 ? total : m_release.assetSize);
    });
}

void UpdateInstaller::onDownloadReadyRead() {
    if (!m_reply || !m_file) return;
    const QByteArray chunk = m_reply->readAll();
    m_received += chunk.size();
    if (m_received > MaxPackageBytes || (m_release.assetSize > 0 && m_received > m_release.assetSize)) {
        m_problem = "The downloaded file is larger than expected.";
        m_reply->abort();
        return;
    }
    m_hash.addData(chunk);
    if (m_file->write(chunk) != chunk.size()) {
        m_problem = "Cannot write the downloaded file: " + m_file->errorString();
        m_reply->abort();
    }
}

void UpdateInstaller::onDownloadFinished() {
    QNetworkReply *reply = m_reply;
    if (!reply) return;
    m_reply = nullptr;
    reply->deleteLater();
    if (m_cancelled) return;
    if (!m_problem.isEmpty()) {
        fail(m_problem);
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        fail("The download failed: " + reply->errorString());
        return;
    }
    const QByteArray rest = reply->readAll();
    if (!rest.isEmpty()) {
        m_received += rest.size();
        m_hash.addData(rest);
        m_file->write(rest);
    }
    if (!m_file->flush()) {
        fail("Cannot write the downloaded file: " + m_file->errorString());
        return;
    }
    m_file->close();
    m_file.reset();
    if (m_release.assetSize > 0 && m_received != m_release.assetSize) {
        fail("The downloaded file has an unexpected size, it was probably cut off.");
        return;
    }
    if (m_hash.result().toHex() != m_expectedHash) {
        fail("The downloaded file is corrupted: its SHA-256 checksum does not match the published one.");
        return;
    }
    startUnpack();
}

void UpdateInstaller::startUnpack() {
    m_step = Step::Unpack;
    emit stageChanged("Unpacking...");
    emit progress(0, 0);
    struct Result {
        bool ok = false;
        QString error;
    };
    auto result = std::make_shared<Result>();
    const QString archive = m_archivePath;
    const QString destination = m_workDir + "/payload";
    const std::atomic_bool *cancelFlag = &m_cancelFlag;
    m_thread = QThread::create([result, archive, destination, cancelFlag]() {
        result->ok = ArchiveExtractor::extract(archive, destination, result->error, cancelFlag);
    });
    connect(m_thread, &QThread::finished, this, [this, result]() {
        onUnpacked(result->ok, result->error);
    });
    m_thread->start();
}

void UpdateInstaller::onUnpacked(bool ok, const QString &error) {
    if (m_thread) {
        m_thread->disconnect(this);
        m_thread->wait();
        delete m_thread;
        m_thread = nullptr;
    }
    if (m_cancelled) {
        finishCancel();
        return;
    }
    if (!ok) {
        fail("The package could not be unpacked: " + error);
        return;
    }
    QDir payload(m_workDir + "/payload");
    const QFileInfoList tops = payload.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    if (tops.size() != 1 || !tops.first().isDir()) {
        fail("The package has an unexpected layout.");
        return;
    }
    m_payloadRoot = tops.first().absoluteFilePath();
    if (!QFileInfo(m_payloadRoot + "/" + UpdateChecker::packageExeName()).isFile()) {
        fail("The package does not contain " + UpdateChecker::packageExeName() + ".");
        return;
    }
    startCheck();
}

void UpdateInstaller::startCheck() {
    m_step = Step::Check;
    emit stageChanged("Testing the new version...");
    emit progress(0, 0);
    const QString exe = m_payloadRoot + "/" + UpdateChecker::packageExeName();
    QFile::setPermissions(exe, QFile::permissions(exe) | QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther);

    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    m_process->setWorkingDirectory(m_payloadRoot);
    connect(m_process, &QProcess::finished, this, [this](int exitCode) { onCheckFinished(exitCode); });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) onCheckFailed("The new version cannot be started on this system.");
    });
    m_processTimeout = new QTimer(this);
    m_processTimeout->setSingleShot(true);
    connect(m_processTimeout, &QTimer::timeout, this, [this]() {
        onCheckFailed("The new version did not respond in time.");
    });
    m_processTimeout->start(CheckTimeoutMs);
    m_process->start(exe, QStringList() << "--version");
}

void UpdateInstaller::onCheckFinished(int exitCode) {
    if (m_cancelled || m_step != Step::Check || !m_process) return;
    const QString output = QString::fromUtf8(m_process->readAll());
    if (m_process->exitStatus() != QProcess::NormalExit || exitCode != 0 || !output.contains(m_release.version)) {
        onCheckFailed("The new version did not pass the start test.");
        return;
    }
    releaseResources();
    m_step = Step::Ready;
    emit ready();
}

void UpdateInstaller::onCheckFailed(const QString &message) {
    if (m_cancelled || m_step != Step::Check) return;
    fail(message);
}

bool UpdateInstaller::install(QString &error) {
    if (m_step != Step::Ready) {
        error = "The update is not ready to be installed.";
        return false;
    }

    QStringList files;
    QDirIterator it(m_payloadRoot, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) files << QDir(m_payloadRoot).relativeFilePath(it.next());
    files.sort();

    const QString backupDir = m_workDir + "/backup";
    struct Moved {
        QString dest;
        QString backup;
        bool hadOld;
    };
    QList<Moved> done;
    bool restoreFailed = false;

    auto rollback = [&]() {
        for (int i = done.size() - 1; i >= 0; --i) {
            const Moved &m = done.at(i);
            if (!QFile::remove(m.dest)) restoreFailed = true;
            if (m.hadOld && !renameFile(m.backup, m.dest)) restoreFailed = true;
        }
    };
    auto failInstall = [&](const QString &what) {
        rollback();
        error = what + (restoreFailed
            ? "\n\nSome of the previous files could not be restored. Please download FGDBuilder again from the release page."
            : "\n\nYour current version of FGDBuilder was restored.");
        return false;
    };

    const QString exeName = UpdateChecker::packageExeName();
    for (const QString &rel : files) {
        const QString source = m_payloadRoot + "/" + rel;
        const QString dest = rel == exeName ? m_exePath : m_installDir + "/" + rel;
        const QString backup = backupDir + "/" + rel;
        const QFileInfo destInfo(dest);
        const bool hadOld = destInfo.exists() || destInfo.isSymLink();
        if (hadOld) {
            if (destInfo.isDir()) return failInstall("Cannot replace a folder with a file: " + QDir::toNativeSeparators(dest));
            if (!QDir().mkpath(QFileInfo(backup).absolutePath()) || !renameFile(dest, backup))
                return failInstall("Cannot move the old file out of the way: " + QDir::toNativeSeparators(dest));
        }
        if (!QDir().mkpath(destInfo.absolutePath()) || !renameFile(source, dest)) {
            if (hadOld && !renameFile(backup, dest)) restoreFailed = true;
            return failInstall("Cannot put the new file in place: " + QDir::toNativeSeparators(dest));
        }
        done.append({dest, backup, hadOld});
    }

    g_pendingRestart = m_exePath;
    m_step = Step::Done;
    removeWorkDir();
    return true;
}
