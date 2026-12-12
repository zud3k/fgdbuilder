#include "UpdateDialog.h"
#include "Version.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTextBrowser>
#include <QVBoxLayout>

UpdateDialog::UpdateDialog(const ReleaseInfo &release, bool canInstall, const QString &reason, QWidget *parent) : QDialog(parent) {
    setWindowTitle("Update Available");
    setMinimumSize(520, 420);

    QVBoxLayout *layout = new QVBoxLayout(this);

    QLabel *title = new QLabel("<b>FGDBuilder " + release.version.toHtmlEscaped() + " is available</b>");
    title->setTextFormat(Qt::RichText);
    layout->addWidget(title);
    layout->addWidget(new QLabel("You have version " + appVersion() + ". What's new:"));

    QTextBrowser *notes = new QTextBrowser;
    notes->setOpenExternalLinks(true);
    if (release.notes.trimmed().isEmpty()) notes->setPlainText("No release notes were provided.");
    else notes->setMarkdown(release.notes);
    layout->addWidget(notes, 1);

    if (!canInstall) {
        QLabel *warning = new QLabel("Automatic installation is not possible: " + reason + "\nYou can download this release manually from its page.");
        warning->setWordWrap(true);
        layout->addWidget(warning);
    }

    QHBoxLayout *buttons = new QHBoxLayout;
    QPushButton *primary = new QPushButton(canInstall ? "Update Now" : "Open Release Page");
    QPushButton *later = new QPushButton("Remind Me Later");
    QPushButton *skip = new QPushButton("Skip This Version");
    later->setDefault(true);
    buttons->addWidget(primary);
    buttons->addStretch();
    buttons->addWidget(later);
    buttons->addWidget(skip);
    layout->addLayout(buttons);

    connect(primary, &QPushButton::clicked, this, [this, canInstall]{ choose(canInstall ? Install : OpenPage); });
    connect(later, &QPushButton::clicked, this, [this]{ choose(Later); });
    connect(skip, &QPushButton::clicked, this, [this]{ choose(Skip); });
}

void UpdateDialog::choose(Choice choice) {
    m_choice = choice;
    accept();
}
