#pragma once
#include "UpdateChecker.h"
#include <QDialog>

class UpdateDialog : public QDialog {
    Q_OBJECT
public:
    enum Choice { Later, Install, OpenPage, Skip };

    UpdateDialog(const ReleaseInfo &release, bool canInstall, const QString &reason, QWidget *parent = nullptr);
    Choice choice() const { return m_choice; }

private:
    void choose(Choice choice);

    Choice m_choice = Later;
};
