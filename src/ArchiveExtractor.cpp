#include "ArchiveExtractor.h"
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <archive.h>
#include <archive_entry.h>
#include <cstdio>

static const qint64 MaxTotalBytes = 1024LL * 1024 * 1024;
static const int MaxEntries = 10000;

namespace {

struct Source {
    QFile file;
    QByteArray buffer = QByteArray(64 * 1024, Qt::Uninitialized);
};

struct Reader {
    archive *handle = nullptr;
    explicit Reader(archive *a) : handle(a) {}
    ~Reader() {
        if (handle) archive_read_free(handle);
    }
};

la_ssize_t readCallback(archive *, void *data, const void **out) {
    Source *s = static_cast<Source *>(data);
    qint64 n = s->file.read(s->buffer.data(), s->buffer.size());
    if (n < 0) return -1;
    *out = s->buffer.constData();
    return static_cast<la_ssize_t>(n);
}

la_int64_t seekCallback(archive *, void *data, la_int64_t offset, int whence) {
    Source *s = static_cast<Source *>(data);
    qint64 target = offset;
    if (whence == SEEK_CUR) target = s->file.pos() + offset;
    else if (whence == SEEK_END) target = s->file.size() + offset;
    if (target < 0 || !s->file.seek(target)) return ARCHIVE_FATAL;
    return static_cast<la_int64_t>(s->file.pos());
}

la_int64_t skipCallback(archive *, void *data, la_int64_t request) {
    Source *s = static_cast<Source *>(data);
    qint64 before = s->file.pos();
    qint64 target = qMin<qint64>(before + request, s->file.size());
    if (!s->file.seek(target)) return 0;
    return static_cast<la_int64_t>(target - before);
}

}

static bool cleanEntryPath(const QString &raw, QString &out, bool &bad) {
    QString p = raw;
    p.replace('\\', '/');
    bad = false;
    if (p.startsWith('/')) { bad = true; return false; }
    QStringList kept;
    for (const QString &part : p.split('/', Qt::SkipEmptyParts)) {
        if (part == ".") continue;
        if (part == ".." || part.contains(':')) { bad = true; return false; }
        kept << part;
    }
    if (kept.isEmpty()) return false;
    out = kept.join('/');
    return true;
}

static QFile::Permissions permissionsFromMode(unsigned int mode) {
    QFile::Permissions p;
    if (mode & 0400) p |= QFile::ReadOwner;
    if (mode & 0200) p |= QFile::WriteOwner;
    if (mode & 0100) p |= QFile::ExeOwner;
    if (mode & 0040) p |= QFile::ReadGroup;
    if (mode & 0020) p |= QFile::WriteGroup;
    if (mode & 0010) p |= QFile::ExeGroup;
    if (mode & 0004) p |= QFile::ReadOther;
    if (mode & 0002) p |= QFile::WriteOther;
    if (mode & 0001) p |= QFile::ExeOther;
    return p;
}

bool ArchiveExtractor::extract(const QString &archivePath, const QString &destDir, QString &error, const std::atomic_bool *cancel) {
    Source source;
    source.file.setFileName(archivePath);
    if (!source.file.open(QIODevice::ReadOnly)) {
        error = "Cannot open the downloaded file: " + source.file.errorString();
        return false;
    }

    Reader reader(archive_read_new());
    archive *a = reader.handle;
    if (!a) {
        error = "Cannot initialize the archive reader.";
        return false;
    }
    if (archive_read_support_format_zip(a) != ARCHIVE_OK
        || archive_read_support_format_tar(a) != ARCHIVE_OK
        || archive_read_support_filter_gzip(a) != ARCHIVE_OK) {
        error = "This build of libarchive cannot read zip and tar.gz archives.";
        return false;
    }
    archive_read_set_callback_data(a, &source);
    archive_read_set_read_callback(a, readCallback);
    archive_read_set_seek_callback(a, seekCallback);
    archive_read_set_skip_callback(a, skipCallback);
    if (archive_read_open1(a) != ARCHIVE_OK) {
        error = QString("The archive cannot be read: ") + archive_error_string(a);
        return false;
    }

    QDir root(destDir);
    QByteArray buffer(64 * 1024, Qt::Uninitialized);
    qint64 total = 0;
    int count = 0;
    archive_entry *entry = nullptr;
    int status;
    while ((status = archive_read_next_header(a, &entry)) == ARCHIVE_OK || status == ARCHIVE_WARN) {
        if (cancel && cancel->load()) {
            error = "Cancelled.";
            return false;
        }
        if (++count > MaxEntries) {
            error = "The archive has too many entries.";
            return false;
        }
        const char *rawName = archive_entry_pathname_utf8(entry);
        if (!rawName) rawName = archive_entry_pathname(entry);
        QString rel;
        bool bad = false;
        if (!rawName || !cleanEntryPath(QString::fromUtf8(rawName), rel, bad)) {
            if (bad) {
                error = "The archive contains an unsafe path.";
                return false;
            }
            continue;
        }
        if (archive_entry_hardlink(entry) || archive_entry_symlink(entry)) {
            error = "The archive contains links, which are not supported: " + rel;
            return false;
        }
        const QString target = root.filePath(rel);
        const unsigned int type = archive_entry_filetype(entry);
        if (type == AE_IFDIR) {
            if (!QDir().mkpath(target)) {
                error = "Cannot create the folder: " + rel;
                return false;
            }
            continue;
        }
        if (type != AE_IFREG) {
            error = "The archive contains an unsupported entry: " + rel;
            return false;
        }
        if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
            error = "Cannot create the folder for: " + rel;
            return false;
        }
        QFile out(target);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            error = "Cannot write " + rel + ": " + out.errorString();
            return false;
        }
        for (;;) {
            auto n = archive_read_data(a, buffer.data(), static_cast<size_t>(buffer.size()));
            if (n == 0) break;
            if (n < 0) {
                error = QString("The archive is damaged: ") + archive_error_string(a);
                return false;
            }
            total += n;
            if (total > MaxTotalBytes) {
                error = "The archive is larger than expected.";
                return false;
            }
            if (out.write(buffer.constData(), static_cast<qint64>(n)) != static_cast<qint64>(n)) {
                error = "Cannot write " + rel + ": " + out.errorString();
                return false;
            }
        }
        out.close();
        const unsigned int mode = archive_entry_perm(entry);
        if (mode) out.setPermissions(permissionsFromMode(mode) | QFile::ReadOwner | QFile::WriteOwner);
    }
    if (status != ARCHIVE_EOF) {
        error = QString("The archive is damaged: ") + archive_error_string(a);
        return false;
    }
    if (count == 0) {
        error = "The archive is empty.";
        return false;
    }
    return true;
}
