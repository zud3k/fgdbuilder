#pragma once
#include "UpdateChecker.h"
#include <QByteArray>
#include <QCryptographicHash>
#include <QFile>
#include <QObject>
#include <QString>
#include <atomic>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;
class QProcess;
class QThread;
class QTimer;

class UpdateInstaller : public QObject {
    Q_OBJECT
public:
    explicit UpdateInstaller(const ReleaseInfo &release, QObject *parent = nullptr);
    ~UpdateInstaller() override;

    static bool canInstallHere(QString &reason);
    static void cleanupLeftovers();
    static void launchPendingRestart();

    void start();
    void cancel();
    bool install(QString &error);

signals:
    void stageChanged(const QString &text);
    void progress(qint64 done, qint64 total);
    void ready();
    void failed(const QString &message);
    void cancelled();

private slots:
    void onChecksumsFinished();
    void onDownloadReadyRead();
    void onDownloadFinished();
    void onUnpacked(bool ok, const QString &error);
    void onCheckFinished(int exitCode);
    void onCheckFailed(const QString &message);

private:
    enum class Step { Idle, Checksums, Download, Unpack, Check, Ready, Done };

    void startDownload();
    void startUnpack();
    void startCheck();
    void fail(const QString &message);
    void finishCancel();
    void releaseResources();
    void removeWorkDir();

    ReleaseInfo m_release;
    QNetworkAccessManager *m_network;
    QNetworkReply *m_reply = nullptr;
    Step m_step = Step::Idle;
    QString m_installDir;
    QString m_exePath;
    QString m_workDir;
    QString m_archivePath;
    QString m_payloadRoot;
    QString m_problem;
    QByteArray m_expectedHash;
    QCryptographicHash m_hash;
    std::unique_ptr<QFile> m_file;
    qint64 m_received = 0;
    QThread *m_thread = nullptr;
    QProcess *m_process = nullptr;
    QTimer *m_processTimeout = nullptr;
    std::atomic_bool m_cancelFlag{false};
    bool m_cancelled = false;
};
