// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "FileEncoding.h"

#include <QFutureWatcher>
#include <QQueue>
#include <memory>

class ScintillaNext;

// Owned by the window. Only one detached document is built at a time.
class LargeFileLoader final : public QObject
{
    Q_OBJECT
public:
    explicit LargeFileLoader(QObject *parent);
    ~LargeFileLoader() override;

    void enqueue(const QString &path, FileEncoding::Type encoding, bool useHistory);
    bool contains(const QString &path) const;
    void cancel();
    void stop();

signals:
    void progress(const QString &path, int percent, int queued);
    // Direct GUI-thread delivery. The receiver owns a successful editor.
    void completed(const QString &path, ScintillaNext *editor, const QString &error);

private:
    struct Request {
        QString path;
        FileEncoding::Type encoding;
        bool useHistory;
    };
    struct Job;
    QQueue<Request> requests;
    QFutureWatcher<void> watcher;
    std::shared_ptr<Job> job;
    std::unique_ptr<ScintillaNext> staging;
    bool cancelled = false;
    bool stopped = false;

    void startNext();
    void finish();
};
