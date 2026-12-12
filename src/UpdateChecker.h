#pragma once
#include <QObject>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;

struct ReleaseInfo {
    QString tag;
    QString version;
    QString title;
    QString notes;
    QUrl pageUrl;
    QString assetName;
    QUrl assetUrl;
    qint64 assetSize = 0;
    QUrl checksumUrl;

    bool hasPackage() const { return assetUrl.isValid() && checksumUrl.isValid(); }
};

class UpdateChecker : public QObject {
    Q_OBJECT
public:
    explicit UpdateChecker(QObject *parent = nullptr);
    bool isBusy() const { return m_reply != nullptr; }
    void check();

    static QNetworkRequest request(const QUrl &url);
    static bool isTrustedUrl(const QUrl &url);
    static QString platformName();
    static QString packageName(const QString &version);
    static QString packageExeName();
    static QString checksumName();

signals:
    void updateAvailable(const ReleaseInfo &release);
    void upToDate();
    void failed(const QString &message);

private slots:
    void onFinished();

private:
    QNetworkAccessManager *m_network;
    QNetworkReply *m_reply = nullptr;
};
