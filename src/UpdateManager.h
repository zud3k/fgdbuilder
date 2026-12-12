#pragma once
#include "UpdateChecker.h"
#include <QObject>
#include <functional>

class QDialog;
class QLabel;
class QProgressBar;
class QWidget;
class UpdateInstaller;

class UpdateManager : public QObject {
    Q_OBJECT
public:
    explicit UpdateManager(QWidget *window);

    void setBeforeInstall(std::function<bool()> hook);
    bool autoCheckEnabled() const;
    void setAutoCheckEnabled(bool on);
    void runStartupTasks();
    void checkNow();

signals:
    void status(const QString &text);
    void restartRequested();

private:
    void handleAvailable(const ReleaseInfo &release);
    void startInstall(const ReleaseInfo &release);
    void onInstallReady();
    void onInstallFailed(const QString &message);
    void endInstall();
    void showFailure(const QString &text);

    QWidget *m_window;
    UpdateChecker *m_checker;
    UpdateInstaller *m_installer = nullptr;
    QDialog *m_progress = nullptr;
    QLabel *m_progressLabel = nullptr;
    QProgressBar *m_progressBar = nullptr;
    ReleaseInfo m_installing;
    std::function<bool()> m_beforeInstall;
    bool m_manual = false;
};
