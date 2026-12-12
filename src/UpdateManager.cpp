#include "UpdateManager.h"
#include "UpdateDialog.h"
#include "UpdateInstaller.h"
#include "Version.h"
#include <QApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkProxyFactory>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

UpdateManager::UpdateManager(QWidget *window) : QObject(window), m_window(window) {
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    m_checker = new UpdateChecker(this);

    connect(m_checker, &UpdateChecker::updateAvailable, this, [this](const ReleaseInfo &release) {
        const bool manual = m_manual;
        m_manual = false;
        if (!manual) {
            QSettings settings("FGDBuilder", "FGDBuilder");
            if (release.version == settings.value("update/skippedVersion").toString()) return;
            if (QApplication::activeModalWidget() || m_installer) return;
        }
        emit status("Update available: FGDBuilder " + release.version);
        handleAvailable(release);
    });
    connect(m_checker, &UpdateChecker::upToDate, this, [this]() {
        const bool manual = m_manual;
        m_manual = false;
        if (!manual) return;
        emit status("FGDBuilder is up to date.");
        QMessageBox::information(m_window, "Check for Updates", "You are running the latest version (" + appVersion() + ").");
    });
    connect(m_checker, &UpdateChecker::failed, this, [this](const QString &message) {
        const bool manual = m_manual;
        m_manual = false;
        if (!manual) return;
        emit status("Could not check for updates.");
        QMessageBox::warning(m_window, "Check for Updates", "Could not check for updates:\n" + message);
    });
}

void UpdateManager::setBeforeInstall(std::function<bool()> hook) {
    m_beforeInstall = std::move(hook);
}

bool UpdateManager::autoCheckEnabled() const {
    QSettings settings("FGDBuilder", "FGDBuilder");
    return settings.value("update/autoCheck", true).toBool();
}

void UpdateManager::setAutoCheckEnabled(bool on) {
    QSettings settings("FGDBuilder", "FGDBuilder");
    settings.setValue("update/autoCheck", on);
}

void UpdateManager::runStartupTasks() {
    if (m_installer) return;
    UpdateInstaller::cleanupLeftovers();
    if (!autoCheckEnabled() || m_checker->isBusy()) return;
    m_manual = false;
    m_checker->check();
}

void UpdateManager::checkNow() {
    if (m_installer) return;
    m_manual = true;
    emit status("Checking for updates...");
    if (!m_checker->isBusy()) m_checker->check();
}

void UpdateManager::handleAvailable(const ReleaseInfo &release) {
    QString reason;
    bool canInstall = release.hasPackage();
    if (!canInstall) reason = "this release has no package with checksums for your system.";
    else canInstall = UpdateInstaller::canInstallHere(reason);

    UpdateDialog dialog(release, canInstall, reason, m_window);
    dialog.exec();
    switch (dialog.choice()) {
    case UpdateDialog::Install:
        startInstall(release);
        break;
    case UpdateDialog::OpenPage:
        QDesktopServices::openUrl(release.pageUrl);
        break;
    case UpdateDialog::Skip: {
        QSettings settings("FGDBuilder", "FGDBuilder");
        settings.setValue("update/skippedVersion", release.version);
        break;
    }
    case UpdateDialog::Later:
        break;
    }
}

void UpdateManager::startInstall(const ReleaseInfo &release) {
    if (m_installer) return;
    if (m_beforeInstall && !m_beforeInstall()) return;

    m_installing = release;
    m_installer = new UpdateInstaller(release, this);

    m_progress = new QDialog(m_window);
    m_progress->setWindowTitle("Updating FGDBuilder");
    m_progress->setWindowModality(Qt::WindowModal);
    m_progress->setMinimumWidth(380);
    QVBoxLayout *layout = new QVBoxLayout(m_progress);
    m_progressLabel = new QLabel("Preparing...");
    m_progressBar = new QProgressBar;
    m_progressBar->setRange(0, 0);
    QPushButton *cancel = new QPushButton("Cancel");
    layout->addWidget(m_progressLabel);
    layout->addWidget(m_progressBar);
    layout->addWidget(cancel, 0, Qt::AlignRight);

    connect(cancel, &QPushButton::clicked, m_installer, &UpdateInstaller::cancel);
    connect(m_progress, &QDialog::rejected, m_installer, &UpdateInstaller::cancel);
    connect(m_installer, &UpdateInstaller::stageChanged, m_progressLabel, &QLabel::setText);
    connect(m_installer, &UpdateInstaller::progress, this, [this](qint64 done, qint64 total) {
        if (!m_progressBar) return;
        if (total <= 0) {
            m_progressBar->setRange(0, 0);
            return;
        }
        m_progressBar->setRange(0, static_cast<int>(total / 1024));
        m_progressBar->setValue(static_cast<int>(done / 1024));
    });
    connect(m_installer, &UpdateInstaller::ready, this, &UpdateManager::onInstallReady);
    connect(m_installer, &UpdateInstaller::failed, this, &UpdateManager::onInstallFailed);
    connect(m_installer, &UpdateInstaller::cancelled, this, &UpdateManager::endInstall);

    m_progress->show();
    m_installer->start();
}

void UpdateManager::onInstallReady() {
    m_progressLabel->setText("Installing...");
    m_progressBar->setRange(0, 0);
    QString error;
    const bool installed = m_installer->install(error);
    endInstall();
    if (!installed) {
        showFailure(error);
        return;
    }
    emit restartRequested();
}

void UpdateManager::onInstallFailed(const QString &message) {
    endInstall();
    showFailure(message + "\n\nYour current version of FGDBuilder was not changed.");
}

void UpdateManager::endInstall() {
    if (m_progress) {
        if (m_installer) m_progress->disconnect(m_installer);
        m_progress->hide();
        m_progress->deleteLater();
        m_progress = nullptr;
        m_progressLabel = nullptr;
        m_progressBar = nullptr;
    }
    if (m_installer) {
        m_installer->disconnect(this);
        m_installer->deleteLater();
        m_installer = nullptr;
    }
}

void UpdateManager::showFailure(const QString &text) {
    QMessageBox box(QMessageBox::Warning, "Update Failed", text, QMessageBox::NoButton, m_window);
    QPushButton *page = box.addButton("Open Release Page", QMessageBox::ActionRole);
    box.addButton("Close", QMessageBox::RejectRole);
    box.exec();
    if (box.clickedButton() == page) QDesktopServices::openUrl(m_installing.pageUrl);
}
