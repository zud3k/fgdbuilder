#pragma once
#include <QString>
#include <atomic>

class ArchiveExtractor {
public:
    static bool extract(const QString &archivePath, const QString &destDir, QString &error, const std::atomic_bool *cancel = nullptr);
};
