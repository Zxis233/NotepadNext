/*
 * This file is part of Notepad Next.
 * Copyright 2022 Justin Dailey
 *
 * Notepad Next is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Notepad Next is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Notepad Next.  If not, see <https://www.gnu.org/licenses/>.
 */


#include "BookMarkDecorator.h"
#include "ScintillaNext.h"
#include "MainWindow.h"
#include "SessionManager.h"
#include "EditorManager.h"
#include "NotepadNextApplication.h"

#include <QDir>
#include <QStandardPaths>
#include <QUuid>


static QString RandomSessionFileName()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

static FileEncoding::Type sessionEncoding(QSettings &settings, const char *key,
                                         FileEncoding::Type fallback)
{
    bool ok = false;
    const int value = settings.value(QLatin1String(key)).toInt(&ok);
    return ok && (FileEncoding::isValid(value) || value == FileEncoding::Unknown)
        ? static_cast<FileEncoding::Type>(value) : fallback;
}

static void restoreSessionEncoding(ScintillaNext *editor, QSettings &settings)
{
    editor->restoreEncoding(sessionEncoding(settings, "Encoding", editor->encoding()),
                            sessionEncoding(settings, "SavedEncoding", editor->savedEncoding()),
                            settings.value("EncodingDetected", false).toBool());
}

// QList<int> cannot be automatically serialized to/from QSettings (i.e. QVariant) so turn it to a QVariantList
static QVariantList QListToQVariantList(const QList<int> intList)
{
    QVariantList vl;
    for (const int i : intList){
        vl.append(i);
    }
    return vl;
}

// Do the opposite of the function above
static QList<int> QVariantListToQList(const QVariantList &variantList) {
    QList<int> intList;
    for (const QVariant &variant : variantList) {
        intList.append(variant.toInt());
    }
    return intList;
}

SessionManager::SessionManager(NotepadNextApplication *app, SessionFileTypes types)
    : app(app)
{
    setSessionFileTypes(types);
}

void SessionManager::setSessionFileTypes(SessionFileTypes types)
{
    fileTypes = types;
}

QDir SessionManager::sessionDirectory() const
{
    QDir d(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));

    d.mkpath("session");
    d.cd("session");

    return d;
}

void SessionManager::saveIntoSessionDirectory(ScintillaNext *editor, const QString &sessionFileName) const
{
    if (editor->saveSessionCopy(sessionDirectory().filePath(sessionFileName)) != QFileDevice::NoError)
        qWarning("Could not save session snapshot: %s", qUtf8Printable(editor->fileErrorString()));
}

SessionManager::SessionFileType SessionManager::determineType(ScintillaNext *editor) const
{
    if (editor->isFile()) {
        if (editor->isSavedToDisk()) {
            return SessionManager::SavedFile;
        }
        else {
            return SessionManager::UnsavedFile;
        }
    }
    else {
        if (!editor->isSavedToDisk()) {
            return SessionManager::TempFile;
        }
        else {
            return SessionManager::None;
        }
    }
}

void SessionManager::clear() const
{
    clearSettings();
    clearDirectory();
}

void SessionManager::clearSettings() const
{
    ApplicationSettings settings;;

    // Clear everything out. There can be left over entries that are no longer needed
    settings.beginGroup("CurrentSession");
    settings.remove("");
}

void SessionManager::clearDirectory() const
{
    QDir d = sessionDirectory();

    for (const QString &f : d.entryList()) {
        d.remove(f);
    }
}

void SessionManager::saveSession(MainWindow *window)
{
    qInfo(Q_FUNC_INFO);

    clear();

    // Early out if no flags are set
    if (fileTypes == SessionManager::None) {
        return;
    }

    const ScintillaNext *currentEditor = window->currentEditor();
    int currentEditorIndex = 0;
    ApplicationSettings settings;;

    settings.beginGroup("CurrentSession");

    settings.beginWriteArray("OpenedFiles");

    int index = 0;
    auto pending = pendingFiles.cbegin();
    const auto savePending = [&](bool all) {
        if (!fileTypes.testFlag(SavedFile))
            return;
        // Preserve the original relative order even when autosave runs
        // before the asynchronous session restore is complete.
        while (pending != pendingFiles.cend() && (all || pending->index <= index)) {
            const auto &entry = (pending++)->values;
            const QString path = entry.value("FilePath").toString();
            if (app->getEditorManager()->getEditorByFilePath(path))
                continue;
            if (path == pendingActiveFile)
                currentEditorIndex = index;
            settings.setArrayIndex(index++);
            for (auto it = entry.cbegin(); it != entry.cend(); ++it)
                settings.setValue(it.key(), it.value());
        }
    };
    for (const auto &editor : window->editors()) {
        SessionFileType editorType = determineType(editor);

        if (fileTypes.testFlag(editorType)) {
            savePending(false);
            settings.setArrayIndex(index);

            if (editorType == SessionManager::SavedFile) {
                storeFileDetails(editor, settings);
            }
            else if (editorType == SessionManager::UnsavedFile) {
                storeUnsavedFileDetails(editor, settings);
            }
            else if (editorType == SessionManager::TempFile) {
                storeTempFile(editor, settings);
            }
            else {
                qWarning("Unknown SessionFileType %d", editorType);
            }

            if (currentEditor == editor && pendingActiveFile.isEmpty()) {
                currentEditorIndex = index;
            }

            ++index;
        }
    }

    savePending(true);
    settings.endArray();

    settings.setValue("CurrentEditorIndex", currentEditorIndex);

    settings.endGroup();
}

void SessionManager::loadSession(MainWindow *window)
{
    qInfo(Q_FUNC_INFO);

    ApplicationSettings settings;;

    settings.beginGroup("CurrentSession");

    ScintillaNext *currentEditor = Q_NULLPTR;
    const int currentEditorIndex = settings.value("CurrentEditorIndex").toInt();
    const int size = settings.beginReadArray("OpenedFiles");

    // NOTE: In theory the fileTypes should determine what is loaded, however if the session fileTypes
    // change from the last time it was saved then it means the settings were manually altered outside of the app,
    // which is non-standard behavior, so just load anything in the file

    int tabIndex = 0;
    for (int index = 0; index < size; ++index) {
        settings.setArrayIndex(index);

        ScintillaNext *editor = Q_NULLPTR;

        if (settings.contains("Type")) {
            const QString type = settings.value("Type").toString();

            if (type == QStringLiteral("File")) {
                const QFileInfo file(settings.value("FilePath").toString());
                if (file.isFile() && file.size() >= ScintillaNext::largeFileThreshold) {
                    QVariantMap entry;
                    for (const auto &key : settings.childKeys())
                        entry.insert(key, settings.value(key));
                    entry.insert("FilePath", file.absoluteFilePath());
                    if (pendingTabIndex(file.absoluteFilePath()) != -1)
                        continue;
                    pendingFiles.append({tabIndex++, entry});
                    if (currentEditorIndex == index)
                        pendingActiveFile = file.absoluteFilePath();
                    continue;
                }
                editor = loadFileDetails(settings);
            }
            else if (type == QStringLiteral("UnsavedFile")) {
                editor = loadUnsavedFileDetails(settings);
            }
            else if (type == QStringLiteral("Temp")) {
                editor = loadTempFile(settings);
            }
            else {
                qDebug("Unknown session entry type: %s", qUtf8Printable(type));
            }

            if (editor) {
                ++tabIndex;
                if (currentEditorIndex == index) {
                    currentEditor = editor;
                }
            }
        }
        else {
            qDebug("Unknown session entry type for index %d", index);
        }
    }

    settings.endArray();

    settings.endGroup();

    if (currentEditor) {
        window->switchToEditor(currentEditor);
    }
    for (const auto &pending : pendingFiles) {
        const auto &entry = pending.values;
        const auto path = entry.value("FilePath").toString();
        const int value = entry.value("Encoding", FileEncoding::Auto).toInt();
        const auto encoding = !FileEncoding::isValid(value) || entry.value("EncodingDetected").toBool()
            ? FileEncoding::Auto : static_cast<FileEncoding::Type>(value);
        window->queueLargeFile(path, encoding == FileEncoding::Utf8 ? FileEncoding::Auto : encoding,
                               encoding == FileEncoding::Auto, path == pendingActiveFile);
    }
}

int SessionManager::pendingTabIndex(const QString &path) const
{
    for (const auto &pending : pendingFiles)
        if (QFileInfo(pending.values.value("FilePath").toString()) == QFileInfo(path))
            return pending.index;
    return -1;
}

void SessionManager::finishPendingRestore(const QString &path, ScintillaNext *editor)
{
    for (auto it = pendingFiles.begin(); it != pendingFiles.end(); ++it) {
        if (it->values.value("FilePath").toString() != path)
            continue;
        const auto entry = it->values;
        auto next = pendingFiles.erase(it);
        if (!editor) {
            for (; next != pendingFiles.end(); ++next)
                --next->index;
        }
        if (pendingActiveFile == path)
            pendingActiveFile.clear();
        if (editor)
            restoreView(editor, entry.value("FirstVisibleLine").toInt() - 1,
                        entry.value("CurrentPosition").toInt(), entry.value("BookMarks").toList());
        break;
    }
}

bool SessionManager::willFileGetStoredInSession(ScintillaNext *editor) const
{
    SessionFileType editorType = determineType(editor);

    // See if the editor type is in the currently supported file types
    return fileTypes.testFlag(editorType);
}

void SessionManager::storeFileDetails(ScintillaNext *editor, QSettings &settings)
{
    settings.setValue("Type", "File");
    settings.setValue("FilePath", editor->getFilePath());

    storeEditorViewDetails(editor, settings);
}

ScintillaNext* SessionManager::loadFileDetails(QSettings &settings)
{
    qInfo(Q_FUNC_INFO);

    const QString filePath = settings.value("FilePath").toString();

    qDebug("Session file: \"%s\"", qUtf8Printable(filePath));

    ScintillaNext *editor = app->getEditorManager()->getEditorByFilePath(filePath);
    if (editor != Q_NULLPTR) {
        qDebug("  file is already open, ignoring");
        return Q_NULLPTR;
    }

    if (QFileInfo::exists(filePath)) {
        auto encoding = sessionEncoding(settings, "Encoding", FileEncoding::Auto);
        if (encoding == FileEncoding::Unknown || settings.value("EncodingDetected", false).toBool())
            encoding = FileEncoding::Auto;
        editor = ScintillaNext::fromFile(filePath, false,
                                       encoding == FileEncoding::Utf8 ? FileEncoding::Auto : encoding,
                                       encoding == FileEncoding::Auto);

        if (editor == Q_NULLPTR) {
            qWarning("  could not be read from disk, ignoring this file for session loading");
            return Q_NULLPTR;
        }

        app->getEditorManager()->manageEditor(editor);

        loadEditorViewDetails(editor, settings);

        return editor;
    }
    else {
        qDebug("  no longer exists on disk, ignoring");
        return Q_NULLPTR;
    }
}

void SessionManager::storeUnsavedFileDetails(ScintillaNext *editor, QSettings &settings)
{
    if (editor->hasDetachedPreview()) {
        storeTempFile(editor, settings);
        return;
    }
    const QString sessionFileName = RandomSessionFileName();

    settings.setValue("Type", "UnsavedFile");
    settings.setValue("FilePath", editor->getFilePath());
    settings.setValue("SessionFileName", sessionFileName);
    settings.setValue("SnapshotFormat", "InternalUtf8");

    storeEditorViewDetails(editor, settings);

    saveIntoSessionDirectory(editor, sessionFileName);
}

ScintillaNext *SessionManager::loadUnsavedFileDetails(QSettings &settings)
{
    qInfo(Q_FUNC_INFO);

    const QString filePath = settings.value("FilePath").toString();
    const QString sessionFileName = settings.value("SessionFileName").toString();
    const QString sessionFilePath = sessionDirectory().filePath(sessionFileName);

    qDebug("Session file: \"%s\"", qUtf8Printable(filePath));
    qDebug("  temp loc: \"%s\"", qUtf8Printable(sessionFilePath));

    ScintillaNext *editor = app->getEditorManager()->getEditorByFilePath(filePath);
    if (editor != Q_NULLPTR) {
        qDebug("  file is already open, ignoring");
        return Q_NULLPTR;
    }

    if (QFileInfo::exists(filePath) && QFileInfo::exists(sessionFilePath)) {
        ScintillaNext *editor = settings.value("SnapshotFormat").toString() == QStringLiteral("InternalUtf8")
            ? ScintillaNext::fromSessionFile(sessionFilePath)
            : ScintillaNext::fromFile(sessionFilePath, false, FileEncoding::Auto, false);

        if (editor == Q_NULLPTR) {
            qWarning("  could not be read from disk, ignoring this file for session loading");
            return Q_NULLPTR;
        }

        // Since this editor has different file path info, treat this as a temporary buffer
        editor->setFileInfo(filePath);
        editor->setTemporary(true);

        restoreSessionEncoding(editor, settings);

        app->getEditorManager()->manageEditor(editor);

        loadEditorViewDetails(editor, settings);

        return editor;
    }
    else {
        // What if just filePath exists?
        qDebug("  no longer exists on disk, ignoring this file for session loading");
        return Q_NULLPTR;
    }
}

void SessionManager::storeTempFile(ScintillaNext *editor, QSettings &settings)
{
    const QString sessionFileName = RandomSessionFileName();

    settings.setValue("Type", "Temp");
    settings.setValue("FileName", editor->getName());
    settings.setValue("SessionFileName", sessionFileName);
    settings.setValue("Language", editor->languageName);
    settings.setValue("SnapshotFormat", "InternalUtf8");

    storeEditorViewDetails(editor, settings);

    saveIntoSessionDirectory(editor, sessionFileName);
}

ScintillaNext *SessionManager::loadTempFile(QSettings &settings)
{
    qInfo(Q_FUNC_INFO);

    const QString fileName = settings.value("FileName").toString();
    const QString sessionFileName = settings.value("SessionFileName").toString();
    const QString languageName = settings.value("Language", QString()).toString();
    const QString fullFilePath = sessionDirectory().filePath(sessionFileName);

    qDebug("Session temp file: \"%s\"", qUtf8Printable(fullFilePath));

    if (QFileInfo::exists(fullFilePath)) {
        ScintillaNext *editor = settings.value("SnapshotFormat").toString() == QStringLiteral("InternalUtf8")
            ? ScintillaNext::fromSessionFile(fullFilePath)
            : ScintillaNext::fromFile(fullFilePath, false, FileEncoding::Auto, false);

        if (editor == Q_NULLPTR) {
            qWarning("  could not be read from disk, ignoring this file for session loading");
            return Q_NULLPTR;
        }

        editor->detachFileInfo(fileName);
        editor->setTemporary(true);

        restoreSessionEncoding(editor, settings);

        app->getEditorManager()->manageEditor(editor);

        loadEditorViewDetails(editor, settings);

        if (!languageName.isEmpty()) {
            qDebug("Setting session file language to \"%s\"", qUtf8Printable(languageName));
            app->setEditorLanguage(editor, languageName);
        }

        return editor;
    }
    else {
        qDebug("  no longer exists on disk, ignoring");
        return Q_NULLPTR;
    }
}

void SessionManager::storeEditorViewDetails(ScintillaNext *editor, QSettings &settings)
{
    settings.setValue("Encoding", static_cast<int>(editor->encoding()));
    settings.setValue("SavedEncoding", static_cast<int>(editor->savedEncoding()));
    settings.setValue("EncodingDetected", editor->encodingWasDetected());
    settings.setValue("FirstVisibleLine", static_cast<int>(editor->firstVisibleLine() + 1)); // Keep it 1-based in the settings just for human-readability
    settings.setValue("CurrentPosition", static_cast<int>(editor->currentPos()));

    BookMarkDecorator *decorator = editor->findChild<BookMarkDecorator*>(QString(), Qt::FindDirectChildrenOnly);
    if (decorator == Q_NULLPTR) {
        qWarning("Editor has no BookMarkDecorator, unable to store bookmarks");
        return;
    }

    QList<int> bookMarkedLines = decorator->bookMarkedLines();
    if (bookMarkedLines.length() > 0)
        settings.setValue("BookMarks", QListToQVariantList(bookMarkedLines));
}

void SessionManager::loadEditorViewDetails(ScintillaNext *editor, QSettings &settings)
{
    restoreView(editor, settings.value("FirstVisibleLine").toInt() - 1,
                settings.value("CurrentPosition").toInt(), settings.value("BookMarks").toList());
}

void SessionManager::restoreView(ScintillaNext *editor, int firstVisibleLine, int currentPosition, const QVariantList &bookmarks)
{
    editor->setFirstVisibleLine(firstVisibleLine);
    editor->setEmptySelection(currentPosition);

    if (!bookmarks.isEmpty())
    {
        QList<int> bookMarkedLines = QVariantListToQList(bookmarks);

        BookMarkDecorator *decorator = editor->findChild<BookMarkDecorator*>(QString(), Qt::FindDirectChildrenOnly);
        if (decorator != Q_NULLPTR) {
            decorator->setBookMarkedLines(bookMarkedLines);
        }
        else {
            qWarning("Editor has no BookMarkDecorator, unable to restore bookmarks");
        }
    }
}
