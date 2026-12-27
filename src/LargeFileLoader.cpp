// SPDX-License-Identifier: GPL-3.0-or-later
#include "LargeFileLoader.h"
#include "FileEncodingHistory.h"
#include "ScintillaNext.h"
#include "ILoader.h"

#include <QApplication>
#include <QPromise>
#include <QThreadPool>
#include <QTimer>
#include <limits>

namespace {
constexpr qsizetype blockSize = 1024 * 1024;
// Several editing and encoding APIs still use signed 32-bit byte positions.
constexpr qint64 maxDocumentSize = std::numeric_limits<int>::max() - blockSize;
}

// The worker owns this state until the future finishes. It never sees a
// widget, a live Scintilla document, or the application's settings.
struct LargeFileLoader::Job
{
    Scintilla::ILoader *loader = nullptr;
    QFileInfo source;
    FileEncoding::Type requested = FileEncoding::Auto;
    FileEncoding::Type detected = FileEncoding::Auto;
    bool usedHistory = false;
    bool fallback = false;
    DocumentFormat format;
    QString error;
    qsizetype length = 0;

    ~Job() {
        if (loader)
            loader->Release();
    }

    void load(QPromise<void> &promise, const QString &path)
    {
        if (promise.isCanceled())
            return;
        source.setFile(path);
        if (!source.isFile()) {
            error = tr("The file changed while loading.");
            return;
        }
        const qint64 size = source.size();
        source.lastModified(); // Cache this version before reading.
        if (size > maxDocumentSize) {
            error = tr("This file is too large for the editor's 32-bit text positions.");
            return;
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            error = file.errorString();
            return;
        }
        QByteArray bytes(size, Qt::Uninitialized);
        for (qint64 offset = 0; offset < size; ) {
            if (promise.isCanceled())
                return;
            const auto n = file.read(bytes.data() + offset, qMin<qint64>(blockSize, size - offset));
            if (n <= 0 || file.error() != QFileDevice::NoError) {
                error = file.error() == QFileDevice::NoError ? tr("The file changed while loading.") : file.errorString();
                return;
            }
            offset += n;
            promise.setProgressValue(int(45LL * offset / size));
        }
        file.close();
        if (promise.isCanceled())
            return;

        // Validate the entire stream, including characters crossing read boundaries.
        QByteArray utf8;
        if (!FileEncoding::decode(bytes, requested, utf8, detected, error)) {
            if (!usedHistory || promise.isCanceled())
                return;
            fallback = true;
            requested = FileEncoding::Auto;
            if (!FileEncoding::decode(bytes, requested, utf8, detected, error))
                return;
        }
        bytes.clear();
        if (promise.isCanceled())
            return;
        length = utf8.size();
        if (length > maxDocumentSize) {
            error = tr("The decoded text is too large for the editor's 32-bit text positions.");
            return;
        }
        promise.setProgressValue(60);
        if (detected != FileEncoding::Unknown)
            format = DocumentFormat::detect(utf8);
        promise.setProgressValue(70);
        for (qsizetype pos = 0; pos < length; ) {
            if (promise.isCanceled())
                return;
            const auto n = qMin(blockSize, length - pos);
            if (loader->AddData(utf8.constData() + pos, n) != SC_STATUS_OK) {
                error = tr("Could not allocate the document.");
                return;
            }
            pos += n;
            promise.setProgressValue(70 + int(29LL * pos / length));
        }
    }
};

LargeFileLoader::LargeFileLoader(QObject *parent) : QObject(parent)
{
    connect(&watcher, &QFutureWatcher<void>::progressValueChanged, this, [this](int value) {
        if (!requests.isEmpty() && !cancelled)
            emit progress(requests.head().path, value, requests.size() - 1);
    });
    connect(&watcher, &QFutureWatcher<void>::finished, this, &LargeFileLoader::finish);
}

LargeFileLoader::~LargeFileLoader()
{
    stop();
}

bool LargeFileLoader::contains(const QString &path) const
{
    const QFileInfo info(path);
    for (const auto &request : requests) {
        if (QFileInfo(request.path) == info)
            return true;
    }
    return false;
}

void LargeFileLoader::enqueue(const QString &path, FileEncoding::Type encoding, bool useHistory)
{
    if (stopped || contains(path))
        return;
    requests.enqueue({QFileInfo(path).absoluteFilePath(), encoding, useHistory});
    if (requests.size() == 1)
        startNext();
    else
        emit progress(requests.head().path, watcher.progressValue(), requests.size() - 1);
}

void LargeFileLoader::startNext()
{
    if (requests.isEmpty()) {
        emit progress({}, 0, 0);
        return;
    }
    const auto request = requests.head();
    cancelled = false;
    staging = std::make_unique<ScintillaNext>(request.path);
    job = std::make_shared<Job>();
    job->requested = request.encoding;
    if (request.useHistory && request.encoding == FileEncoding::Auto) {
        job->requested = FileEncodingHistory::lookup(request.path);
        job->usedHistory = job->requested != FileEncoding::Auto;
    }
    // CreateLoader also resets its host's folding state. Use only the fresh
    // staging view and leave large allocations to the worker.
    job->loader = reinterpret_cast<Scintilla::ILoader *>(staging->createLoader(0, SC_DOCUMENTOPTION_STYLES_NONE));
    if (!job->loader) {
        job->error = tr("Could not allocate the document.");
        QTimer::singleShot(0, this, &LargeFileLoader::finish);
        return;
    }

    auto promise = std::make_shared<QPromise<void>>();
    promise->start();
    promise->setProgressRange(0, 100);
    watcher.setFuture(promise->future());
    emit progress(request.path, 0, requests.size() - 1);
    QThreadPool::globalInstance()->start([data = job, path = request.path, promise] {
        try {
            data->load(*promise, path);
        }
        catch (const std::bad_alloc &) {
            data->error = tr("Could not allocate the document.");
        }
        catch (...) {
            data->error = tr("Could not load the document.");
        }
        promise->finish();
    });
}

void LargeFileLoader::cancel()
{
    cancelled = true;
    watcher.cancel();
}

void LargeFileLoader::stop()
{
    stopped = true;
    cancel();
    requests.clear();
    staging.reset();
    job.reset();
}

void LargeFileLoader::finish()
{
    if (stopped)
        return;
    // Do not publish a new tab inside a save/close confirmation's event loop.
    if (QApplication::activeModalWidget()) {
        QTimer::singleShot(100, this, &LargeFileLoader::finish);
        return;
    }
    const QString path = requests.head().path;
    QString error = job->error;
    if (!cancelled && error.isEmpty()) {
        const QFileInfo now(path);
        if (!now.isFile() || now.size() != job->source.size() || now.lastModified() != job->source.lastModified()) {
            error = tr("The file changed while loading.");
        }
        else {
            const bool guessed = job->requested == FileEncoding::Auto &&
                (job->detected == FileEncoding::Gbk || job->detected == FileEncoding::ShiftJis);
            const auto doc = reinterpret_cast<sptr_t>(job->loader->ConvertToDocument());
            job->loader = nullptr;
            if (!doc || !staging->attachLoadedDocument(doc, job->source, job->detected, guessed, job->format)
                    || staging->length() != job->length)
                error = tr("Could not load the document.");
            else if (job->fallback)
                FileEncodingHistory::forget(path);
            else if (job->usedHistory)
                FileEncodingHistory::remember(path, job->detected);
        }
    }

    auto editor = !cancelled && error.isEmpty() ? staging.release() : nullptr;
    staging.reset();
    job.reset();
    requests.dequeue();
    emit completed(path, editor, cancelled ? QString() : error);
    if (!stopped && !job)
        startNext();
}
