// SPDX-License-Identifier: GPL-3.0-or-later
#include "ApplicationSettings.h"
#include "EditorManager.h"
#include "FileEncodingHistory.h"
#include "LargeFileLoader.h"
#include "MainWindow.h"
#include "NotepadNextApplication.h"
#include "SessionManager.h"
#include "QuickFindWidget.h"

#include <QElapsedTimer>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#define CHECK(test) do { if (!(test)) { \
    std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #test); return 1; \
} } while (false)

static bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

int main(int argc, char **argv)
{
    QTemporaryDir temp;
    CHECK(temp.isValid());
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, temp.path());
    QCoreApplication::setOrganizationName("NotepadNextTests");
    QCoreApplication::setApplicationName("LargeFile" + QString::number(QCoreApplication::applicationPid()));
    NotepadNextApplication app(argc, argv);
    CHECK(app.isPrimary() && app.init());
    MainWindow *window = nullptr;
    for (auto widget : app.topLevelWidgets())
        if (auto main = qobject_cast<MainWindow *>(widget))
            window = main;
    CHECK(window);
    QApplication::setActiveWindow(window);
    QTest::qWait(50);
    auto manager = app.getEditorManager();
    auto loader = window->findChild<LargeFileLoader *>();
    auto cancel = window->findChild<QPushButton *>("cancelFileLoading");
    CHECK(loader && cancel);
    auto loaded = [&](const QString &path) {
        return QTest::qWaitFor([&] { return !loader->contains(path); }, 30000);
    };
    const QString path = temp.filePath("data.yaml");
    const QString second = temp.filePath("other.txt");
    const QString small = temp.filePath("small.cpp");
    const auto line = "  key: " + QByteArray(119, 'A') + "\r\n";
    const auto bytes = line.repeated(ScintillaNext::largeFileThreshold / line.size());
    CHECK(bytes.size() == ScintillaNext::largeFileThreshold);
    CHECK(writeFile(path, bytes) && writeFile(second, bytes + "\n\tend"));
    CHECK(writeFile(small, "int main() {}\n"));

    // No partially loaded editor, stale history update or lost initial tab.
    FileEncodingHistory::remember(path, FileEncoding::Utf8);
    auto initial = window->currentEditor();
    CHECK(initial);
    window->openFile(path);
    CHECK(loader->contains(path) && cancel->isVisible() && !manager->getEditorByFilePath(path));
    cancel->click();
    CHECK(loaded(path) && !manager->getEditorByFilePath(path));
    CHECK(window->currentEditor() == initial && FileEncodingHistory::lookup(path) == FileEncoding::Utf8);
    std::puts("PASS cancel without publication");

    int heartbeats = 0;
    QTimer heartbeat;
    QObject::connect(&heartbeat, &QTimer::timeout, [&] { ++heartbeats; });
    QElapsedTimer elapsed;
    elapsed.start();
    heartbeat.start(5);
    window->openFile(path);
    const auto returned = elapsed.elapsed();
    window->openFile(path);
    window->goToFileLine(path, 42);
    CHECK(loader->contains(path));
    CHECK(loaded(path));
    heartbeat.stop();
    std::printf("Opened %lld bytes, open returned in %lld ms, completed in %lld ms, %d GUI ticks\n",
                qlonglong(bytes.size()), qlonglong(returned), qlonglong(elapsed.elapsed()), heartbeats);
    auto big = manager->getEditorByFilePath(path);
    CHECK(big && window->editorCount() == 1 && big == window->currentEditor());
    CHECK(big->largeFileMode() && !big->readOnly() && big->isSavedToDisk());
    CHECK(big->length() == bytes.size() && big->lineFromPosition(big->currentPos()) == 42);
    CHECK(!big->needsFormatUpdate() && big->documentFormat().crlf == bytes.size() / line.size());
    CHECK(big->languageName == "YAML" && !big->useTabs() && big->indent() == 2);
    CHECK((big->documentOptions() & SC_DOCUMENTOPTION_STYLES_NONE) && big->undoCollection());
    big->insertText(0, "x");
    CHECK(big->canUndo() && big->canSaveToDisk());
    big->undo();
    CHECK(big->isSavedToDisk() && big->length() == bytes.size());
    const auto copy = temp.filePath("copy.txt");
    CHECK(big->saveCopyAs(copy) == QFileDevice::NoError);
    QFile check(copy);
    CHECK(check.open(QIODevice::ReadOnly) && check.readAll() == bytes);
    {
        QuickFindWidget search(window);
        search.setEditor(big);
        auto input = search.findChild<QLineEdit *>();
        CHECK(input);
        big->gotoPos(0);
        input->setText("key");
        CHECK(big->selectionEmpty());
        QTest::keyClick(input, Qt::Key_Return);
        CHECK(big->selectionStart() == 2 && big->selectionEnd() == 5);
        QTest::keyClick(input, Qt::Key_Return);
        CHECK(big->selectionStart() == line.size() + 2);
    }
    std::puts("PASS threshold, deduplication, navigation, indentation, undo and byte-exact save");

    window->openFile(second);
    window->openFile(small);
    auto normal = manager->getEditorByFilePath(small);
    CHECK(normal && !normal->largeFileMode());
    CHECK(loaded(second));
    auto mixed = manager->getEditorByFilePath(second);
    CHECK(mixed && mixed->documentFormat().mixedEols() && mixed->documentFormat().mixedIndentation(4));
    CHECK(window->currentEditor() == normal);
    app.getSettings()->setWordWrap(true);
    CHECK(normal->wrapMode() == SC_WRAP_WORD && big->wrapMode() == SC_WRAP_NONE);
    app.setEditorLanguage(big, "HTML");
    CHECK(big->marginWidthN(2) == 0 && big->wrapMode() == SC_WRAP_NONE);
    std::puts("PASS background focus, mixed formats and per-document feature isolation");

    const QString unknown = temp.filePath("raw.bin");
    const QString utf16 = temp.filePath("wide.txt");
    CHECK(writeFile(unknown, bytes + QByteArray::fromHex("0081")));
    const QByteArray wide = QByteArray::fromHex("fffe") + QByteArray::fromHex("61620a00").repeated(bytes.size() / 4);
    CHECK(writeFile(utf16, wide));
    window->openFile(unknown);
    window->openFile(utf16);
    CHECK(loaded(utf16) && loaded(unknown));
    auto raw = manager->getEditorByFilePath(unknown);
    auto unicode = manager->getEditorByFilePath(utf16);
    CHECK(raw && raw->hasUnknownEncoding() && raw->readOnly() && raw->length() == bytes.size() + 2);
    CHECK(unicode && unicode->encoding() == FileEncoding::Utf16LE && unicode->lineCount() == bytes.size() / 4 + 1);
    CHECK(window->currentEditor() == unicode);
    std::puts("PASS queued loading, UTF-16 and unknown-encoding preview");

    // Recovery must not lose a pending saved-file entry if autosave runs
    // before the worker returns. Include a CRLF split across read blocks.
    const QString sessionPath = temp.filePath("session.log");
    {
        QFile f(sessionPath);
        CHECK(f.open(QIODevice::WriteOnly));
        CHECK(f.write("x", 1) == 1);
        for (int i = 0; i < 5; ++i)
            CHECK(f.write(bytes) == bytes.size());
    }
    app.getSettings()->setRestorePreviousSession(true);
    {
        QSettings session;
        session.beginGroup("CurrentSession");
        session.setValue("CurrentEditorIndex", 1);
        session.beginWriteArray("OpenedFiles");
        session.setArrayIndex(0);
        session.setValue("Type", "File");
        session.setValue("FilePath", temp.filePath("missing.txt"));
        session.setArrayIndex(1);
        session.setValue("Type", "File");
        session.setValue("FilePath", sessionPath);
        session.setValue("CurrentPosition", 1234);
        session.setValue("FirstVisibleLine", 1);
        session.setValue("Encoding", int(FileEncoding::Utf8));
        session.endArray();
    }
    auto sessions = app.getSessionManager();
    heartbeats = 0;
    elapsed.restart();
    heartbeat.start();
    sessions->loadSession(window);
    const auto sessionReturn = elapsed.elapsed();
    CHECK(loader->contains(sessionPath) && !manager->getEditorByFilePath(sessionPath));
    sessions->saveSession(window);
    {
        QSettings session;
        session.beginGroup("CurrentSession");
        const int index = session.value("CurrentEditorIndex").toInt();
        const int count = session.beginReadArray("OpenedFiles");
        CHECK(index == 0 && index < count);
        session.setArrayIndex(index);
        CHECK(session.value("FilePath").toString() == sessionPath);
        CHECK(session.value("CurrentPosition").toInt() == 1234);
        session.endArray();
    }
    CHECK(loaded(sessionPath));
    heartbeat.stop();
    auto restored = manager->getEditorByFilePath(sessionPath);
    CHECK(restored && restored->currentPos() == 1234 && restored == window->currentEditor());
    CHECK(window->editors().first() == restored);
    CHECK(restored->documentFormat().crlf == 5 * bytes.size() / line.size());
    CHECK(restored->lineCount() == restored->documentFormat().crlf + 1);
    CHECK(heartbeats > 0);
    std::printf("PASS 100 MiB session, returned in %lld ms, completed in %lld ms, %d GUI ticks\n",
                qlonglong(sessionReturn), qlonglong(elapsed.elapsed()), heartbeats);

    // Hold GUI delivery until the worker has been given a chance to read
    // the source. An external append must never silently publish stale data.
    LargeFileLoader isolated(nullptr);
    QString failure;
    const QString changed = temp.filePath("changed.txt");
    CHECK(writeFile(changed, bytes));
    bool appended = false;
    QObject::connect(&isolated, &LargeFileLoader::progress, [&](const QString &, int percent, int) {
        if (!appended && percent > 0) {
            QFile f(changed);
            appended = f.open(QIODevice::Append) && f.write("x", 1) == 1;
        }
    });
    QObject::connect(&isolated, &LargeFileLoader::completed, [&](const QString &, ScintillaNext *editor, const QString &error) {
        failure = error;
        delete editor;
    });
    isolated.enqueue(changed, FileEncoding::Auto, true);
    CHECK(QTest::qWaitFor([&] { return !isolated.contains(changed); }, 30000));
    CHECK(appended && !failure.isEmpty());
    std::puts("PASS mid-load modification rejected");

    // Do not discard an edit to the initially blank tab while a read is pending.
    window->closeAllFiles();
    QTest::qWait(80);
    if (!window->editorCount())
        window->newFile();
    auto blank = window->currentEditor();
    CHECK(blank && !blank->isFile());
    window->openFile(path);
    blank->insertText(0, "draft");
    CHECK(loaded(path) && manager->getEditorByFilePath(path));
    CHECK(window->editors().contains(blank) && window->currentEditor() == blank);
    CHECK(blank->length() == 5 && blank->canSaveToDisk());
    std::puts("PASS draft in initial tab preserved");

    const auto again = temp.filePath("shutdown.txt");
    CHECK(writeFile(again, bytes));
    window->openFile(again);
    CHECK(loader->contains(again));
    loader->stop();
    QTest::qWait(100);
    CHECK(!manager->getEditorByFilePath(again));
    return 0;
}
