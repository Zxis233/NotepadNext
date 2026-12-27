/*
 * This file is part of Notepad Next.
 * Copyright 2019 Justin Dailey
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


#include "ScintillaNext.h"
#include "FileEncodingHistory.h"
#include "Theme.h"
#include "Finder.h"
#include "ScintillaCommenter.h"
#include "UndoAction.h"

#include "ByteArrayUtils.h"
#include <cinttypes>

#include <QDir>
#include <QMouseEvent>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QPalette>
#include <QVector>
#include <QPair>


static QFileDevice::FileError writeBytes(const QByteArray &data, const QString &path, QString &error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        error = file.errorString();
        return file.error();
    }
    if (file.write(data) != data.size()) {
        error = file.errorString();
        file.cancelWriting();
        return QFileDevice::WriteError;
    }
    if (!file.commit()) {
        error = file.errorString();
        return file.error();
    }
    error.clear();
    return QFileDevice::NoError;
}

static QFileDevice::FileError writeToDisk(const QByteArray &data, const QString &path,
                                         FileEncoding::Type encoding, QString &error)
{
    QByteArray encoded;
    if (!FileEncoding::encode(data, encoding, encoded, error))
        return QFileDevice::WriteError;
    return writeBytes(encoded, path, error);
}

static bool isNewlineCharacter(char c)
{
    return c == '\n' || c == '\r';
}

ScintillaNext::ScintillaNext(QString name, QWidget *parent) :
    ScintillaEdit(parent),
    name(name),
    indicatorResources(INDICATOR_MAX + 1)
{
    // Match the Redo action when Scintilla handles the key directly.
    clearCmdKey('Y' + (SCMOD_CTRL << 16));
    assignCmdKey('Z' + ((SCMOD_CTRL | SCMOD_SHIFT) << 16), SCI_REDO);

    // Match the application palette from construction, before file loading,
    // docking or language setup can expose Scintilla's default white surface.
    // EditorManager will install the full font and language styles later.
    const int background = Theme::scintillaColour(palette().color(QPalette::Base).rgb());
    const int foreground = Theme::scintillaColour(palette().color(QPalette::Text).rgb());
    styleSetBack(STYLE_DEFAULT, background);
    styleSetFore(STYLE_DEFAULT, foreground);
    styleClearAll();
    setFoldMarginColour(true, background);
    setFoldMarginHiColour(true, background);

    // Per the scintilla documentation, some parts of the range are not generally available
    setCodePage(SC_CP_UTF8);
    indicatorResources.disableRange(0, 7);
    indicatorResources.disableRange(INDICATOR_IME, INDICATOR_IME_MAX);
    indicatorResources.disableRange(INDICATOR_HISTORY_REVERTED_TO_ORIGIN_INSERTION, INDICATOR_HISTORY_REVERTED_TO_MODIFIED_DELETION);

    connect(this, &ScintillaNext::modified, this, [this](Scintilla::ModificationFlags changes,
            Scintilla::Position pos, Scintilla::Position count, Scintilla::Position lines, const QByteArray &text) {
        if (formatDirty || (!Scintilla::FlagSet(changes, Scintilla::ModificationFlags::InsertText) &&
                            !Scintilla::FlagSet(changes, Scintilla::ModificationFlags::DeleteText)))
            return;

        // A small edit past the first content byte cannot affect indentation.
        // Check the bytes too: replacing CRLF with LF doesn't change line count.
        if (lines == 0 && count <= 256 && text.size() == count && !text.contains('\r') && !text.contains('\n') &&
            pos > lineIndentPosition(lineFromPosition(pos)))
            return;
        formatDirty = true;
    });
}

ScintillaNext::~ScintillaNext()
{
}

ScintillaNext *ScintillaNext::fromFile(const QString &filePath, bool tryToCreate,
                                     FileEncoding::Type encoding, bool useEncodingHistory)
{
    QFile file(filePath);
    ScintillaNext *editor = new ScintillaNext(file.fileName());

    if(tryToCreate && !file.exists()) {
        qInfo("Trying to create %s", qUtf8Printable(filePath));
        QDir d;
        d.mkpath(QFileInfo(file).path());

        QFile f(filePath);
        f.open(QIODevice::WriteOnly);
        f.close();
    }

    const auto remembered = encoding == FileEncoding::Auto && useEncodingHistory
        ? FileEncodingHistory::lookup(filePath) : FileEncoding::Auto;
    bool readSuccessful = editor->readFromDisk(file, remembered == FileEncoding::Auto ? encoding : remembered);
    if (!readSuccessful && remembered != FileEncoding::Auto) {
        // An external edit may have invalidated the remembered codec. Leave
        // the file accessible so the user can choose another one manually.
        file.close();
        readSuccessful = editor->readFromDisk(file, FileEncoding::Auto);
        // Keep the preference if both reads fail (for example, a temporary
        // I/O error). Only a usable fallback proves we can discard the hint.
        if (readSuccessful)
            FileEncodingHistory::forget(filePath);
    }
    else if (readSuccessful && remembered != FileEncoding::Auto) {
        // A BOM may override the history; retain the actual decoded encoding.
        FileEncodingHistory::remember(filePath, editor->savedEncoding());
    }

    if (!readSuccessful) {
        delete editor;
        return Q_NULLPTR;
    }

    editor->setFileInfo(filePath);
    editor->largeFile = file.size() >= largeFileThreshold;

    return editor;
}

ScintillaNext *ScintillaNext::fromSessionFile(const QString &filePath)
{
    auto editor = new ScintillaNext(filePath);
    QFile file(filePath);
    if (!editor->readFromDisk(file, FileEncoding::Auto, true)) {
        delete editor;
        return nullptr;
    }
    editor->setFileInfo(filePath);
    editor->largeFile = file.size() >= largeFileThreshold;
    return editor;
}

QString ScintillaNext::eolModeToString(int eolMode)
{
    if (eolMode == SC_EOL_CRLF)
        return QStringLiteral("crlf");
    else if (eolMode == SC_EOL_CR)
        return QStringLiteral("cr");
    else if (eolMode == SC_EOL_LF)
        return QStringLiteral("lf");
    else
        return QString(); // unknown
}

int ScintillaNext::stringToEolMode(QString eolMode)
{
    if (eolMode == QStringLiteral("crlf"))
        return SC_EOL_CRLF;
    else if (eolMode == QStringLiteral("cr"))
        return SC_EOL_CR;
    else if (eolMode == QStringLiteral("lf"))
        return SC_EOL_LF;
    else
        return -1;
}

const DocumentFormat &ScintillaNext::documentFormat()
{
    if (formatDirty) {
        // Reading across the gap would move it away from the user's caret.
        const auto gap = gapPosition();
        const auto size = length();
        auto view = [this](sptr_t start, sptr_t count) {
            return count ? QByteArrayView(reinterpret_cast<const char *>(rangePointer(start, count)), count)
                         : QByteArrayView();
        };
        format = hasUnknownEncoding() ? DocumentFormat{} : DocumentFormat::detect(view(0, gap), view(gap, size - gap));
        formatDirty = false;
    }
    return format;
}

int ScintillaNext::allocateIndicator(const QString &name)
{
    return indicatorResources.requestResource(name);
}

void ScintillaNext::goToRange(const Sci_CharacterRange &range)
{
    qInfo(Q_FUNC_INFO);

    if (isRangeValid(range)) {
        // Lines can be folded so make sure they are visible
        ensureVisible(lineFromPosition(range.cpMin));
        ensureVisible(lineFromPosition(range.cpMax));

        setSelection(range.cpMax, range.cpMin);
        scrollRange(range.cpMax, range.cpMin);
    }
}

QByteArray ScintillaNext::eolString() const
{
    const int eol = eOLMode();

    if (eol == SC_EOL_LF) return QByteArrayLiteral("\n");
    else if (eol == SC_EOL_CRLF) return QByteArrayLiteral("\r\n");
    else return QByteArrayLiteral("\r");
}

bool ScintillaNext::lineIsEmpty(int line)
{
    return (lineEndPosition(line) - positionFromLine(line)) == 0;
}

void ScintillaNext::deleteLine(int line)
{
    deleteRange(positionFromLine(line), lineLength(line));
}

void ScintillaNext::cutAllowLine()
{
    if (selectionEmpty()) {
        copyAllowLine();
        lineDelete();
    }
    else {
        cut();
    }
}

Sci_CharacterRange ScintillaNext::getContextText()
{
    if (!selectionEmpty()) {
        if (selections() == 1) {
            int start = selectionStart();
            int end = selectionEnd();

            if (end - start < 1024 &&
                lineFromPosition(start) == lineFromPosition(end)) {
                return { start, end };
            }
        }

        return { INVALID_POSITION, INVALID_POSITION };
    }

    return wordAtPosition(currentPos());
}

Sci_CharacterRange ScintillaNext::wordAtPosition(int pos)
{
    int start = wordStartPosition(pos, true);
    int end = wordEndPosition(pos, true);

    if (end > start) {
        return { start, end };
    }

    return { INVALID_POSITION, INVALID_POSITION };
}

void ScintillaNext::modifyFoldLevels(int level, int action)
{
    const int totalLines = lineCount();

    int line = 0;
    while (line < totalLines) {
        int foldFlags = foldLevel(line); // Even though its called fold level it contains several other flags
        bool isHeader = foldFlags & SC_FOLDLEVELHEADERFLAG;
        int actualLevel = (foldFlags & SC_FOLDLEVELNUMBERMASK) - SC_FOLDLEVELBASE;

        if (isHeader && actualLevel == level) {
            foldLine(line, action);
            line = lastChild(line, -1) + 1;
        }
        else {
            ++line;
        }
    }
}

void ScintillaNext::foldAllLevels(int level)
{
    modifyFoldLevels(level, SC_FOLDACTION_CONTRACT);
}

void ScintillaNext::unFoldAllLevels(int level)
{
    modifyFoldLevels(level, SC_FOLDACTION_EXPAND);
}

void ScintillaNext::unfoldAllExceptSelected()
{
    setFoldsExceptSelected(true);
}

void ScintillaNext::foldAllExceptSelected()
{
    setFoldsExceptSelected(false);
}

void ScintillaNext::setFoldsExceptSelected(bool expand)
{
    // Idle styling may not have calculated folds outside the visible area yet.
    colourise(0, -1);

    QVector<QPair<sptr_t, sptr_t>> protectedRegions;
    for (sptr_t selection = 0; selection < selections(); ++selection) {
        // Match VS Code: use each selection's start, also for reversed ranges.
        sptr_t header = lineFromPosition(selectionNStart(selection));
        if (!(foldLevel(header) & SC_FOLDLEVELHEADERFLAG))
            header = foldParent(header);
        if (header >= 0) {
            const QPair<sptr_t, sptr_t> region(header, lastChild(header, -1));
            if (!protectedRegions.contains(region))
                protectedRegions.append(region);
        }
    }

    sptr_t topDocumentLine = docLineFromVisible(firstVisibleLine());
    sptr_t topWrapOffset = firstVisibleLine() - visibleFromDocLine(topDocumentLine);
    // Visit parents before children; hidden children only need their saved
    // expanded state changed, without revealing a protected parent.
    for (sptr_t line = 0; line < lineCount(); ++line) {
        if (!(foldLevel(line) & SC_FOLDLEVELHEADERFLAG) || foldExpanded(line) == expand)
            continue;
        const sptr_t end = lastChild(line, -1);
        bool protectedRegion = false;
        for (const auto &region : protectedRegions) {
            if ((line <= region.first && end >= region.second) ||
                (line >= region.first && end <= region.second)) {
                protectedRegion = true;
                break;
            }
        }
        if (protectedRegion)
            continue;

        if (lineVisible(line))
            foldLine(line, expand ? SC_FOLDACTION_EXPAND : SC_FOLDACTION_CONTRACT);
        else
            // FoldLine on a hidden header reveals its parents and moves the
            // caret. Only update its state while its protected parent is shut.
            setFoldExpanded(line, expand);
    }
    // The former top line may now be hidden. Anchor to its nearest visible
    // fold header instead, without reopening that fold to restore scrolling.
    while (topDocumentLine >= 0 && !lineVisible(topDocumentLine)) {
        topDocumentLine = foldParent(topDocumentLine);
        topWrapOffset = 0;
    }
    if (topDocumentLine >= 0)
        setFirstVisibleLine(visibleFromDocLine(topDocumentLine) + topWrapOffset);
}

void ScintillaNext::deleteLeadingEmptyLines()
{
    while (lineCount() > 1 && lineIsEmpty(0)) {
        deleteLine(0);
    }
}

void ScintillaNext::deleteTrailingEmptyLines()
{
    const int docLength = length();
    int position = docLength;

    while (position > 0 && isNewlineCharacter(charAt(position - 1))) {
        position--;
    }

    deleteRange(position, docLength - position);
}

bool ScintillaNext::isSavedToDisk() const
{
    return !canSaveToDisk();
}

bool ScintillaNext::canSaveToDisk() const
{
    // The buffer can be saved if:
    // - It is marked as a temporary since as soon as it gets saved it is no longer a temporary buffer
    // - A modified file
    // - A missing file since as soon as it is saved it is no longer missing.
    return temporary || fileEncoding != diskEncoding ||
           (bufferType == ScintillaNext::New && modify()) ||
           (bufferType == ScintillaNext::File && modify()) ||
            (bufferType == ScintillaNext::FileMissing);
}

void ScintillaNext::setName(const QString &name)
{
    this->name = name;

    emit renamed();
}

bool ScintillaNext::isFile() const
{
    return bufferType == ScintillaNext::File || bufferType == ScintillaNext::FileMissing;
}

QFileInfo ScintillaNext::getFileInfo() const
{
    Q_ASSERT(isFile());

    return fileInfo;
}

QString ScintillaNext::getPath() const
{
    Q_ASSERT(isFile());

    return QDir::toNativeSeparators(fileInfo.canonicalPath());
}

QString ScintillaNext::getFilePath() const
{
    Q_ASSERT(isFile());

    return QDir::toNativeSeparators(fileInfo.canonicalFilePath());
}

void ScintillaNext::setFoldMarkers(const QString &type)
{
    QMap<QString, QList<int>> map{
        {"simple", {SC_MARK_MINUS, SC_MARK_PLUS, SC_MARK_EMPTY, SC_MARK_EMPTY, SC_MARK_EMPTY, SC_MARK_EMPTY, SC_MARK_EMPTY}},
        {"arrow",  {SC_MARK_ARROWDOWN, SC_MARK_ARROW, SC_MARK_EMPTY, SC_MARK_EMPTY, SC_MARK_EMPTY, SC_MARK_EMPTY, SC_MARK_EMPTY}},
        {"circle", {SC_MARK_CIRCLEMINUS, SC_MARK_CIRCLEPLUS, SC_MARK_VLINE, SC_MARK_LCORNERCURVE, SC_MARK_CIRCLEPLUSCONNECTED, SC_MARK_CIRCLEMINUSCONNECTED, SC_MARK_TCORNERCURVE }},
        {"box",    {SC_MARK_BOXMINUS, SC_MARK_BOXPLUS, SC_MARK_VLINE, SC_MARK_LCORNER, SC_MARK_BOXPLUSCONNECTED, SC_MARK_BOXMINUSCONNECTED, SC_MARK_TCORNER }},
    };

    if (!map.contains(type))
        return;

    const auto types = map[type];
    markerDefine(SC_MARKNUM_FOLDEROPEN, types[0]);
    markerDefine(SC_MARKNUM_FOLDER, types[1]);
    markerDefine(SC_MARKNUM_FOLDERSUB, types[2]);
    markerDefine(SC_MARKNUM_FOLDERTAIL, types[3]);
    markerDefine(SC_MARKNUM_FOLDEREND, types[4]);
    markerDefine(SC_MARKNUM_FOLDEROPENMID, types[5]);
    markerDefine(SC_MARKNUM_FOLDERMIDTAIL, types[6]);
}

void ScintillaNext::close()
{
    emit closed();

    deleteLater();
}

ScintillaNext::BomType ScintillaNext::bom() const
{
    switch (fileEncoding) {
    case FileEncoding::Utf8Bom: return BomType::Utf8;
    case FileEncoding::Utf16LE: return BomType::Utf16LE;
    case FileEncoding::Utf16BE: return BomType::Utf16BE;
    default: return BomType::None;
    }
}

void ScintillaNext::setEncoding(FileEncoding::Type encoding)
{
    if (hasUnknownEncoding() || !FileEncoding::isValid(encoding) || encoding == fileEncoding)
        return;
    fileEncoding = encoding;
    emit encodingChanged();
    emit savePointChanged(canSaveToDisk());
}

void ScintillaNext::restoreEncoding(FileEncoding::Type encoding, FileEncoding::Type savedEncoding, bool detected)
{
    const bool unknown = encoding == FileEncoding::Unknown && savedEncoding == FileEncoding::Unknown;
    if (!unknown && (!FileEncoding::isValid(encoding) || !FileEncoding::isValid(savedEncoding)))
        return;
    fileEncoding = encoding;
    diskEncoding = savedEncoding;
    formatDirty = true;
    detectedLegacyEncoding = detected && !unknown;
    if (unknown)
        setReadOnly(true);
    emit encodingChanged();
    emit savePointChanged(canSaveToDisk());
}

void ScintillaNext::confirmSavedEncoding()
{
    diskEncoding = fileEncoding;
    if (detectedLegacyEncoding) {
        detectedLegacyEncoding = false;
        emit encodingChanged();
    }
}

QFileDevice::FileError ScintillaNext::save()
{
    qInfo(Q_FUNC_INFO);

    Q_ASSERT(isFile());

    emit aboutToSave();

    const QByteArray data = QByteArray::fromRawData((char*)characterPointer(), textLength());
    const QString path = fileInfo.filePath();
    QFileDevice::FileError writeSuccessful = writeToDisk(data, path, fileEncoding, lastFileError);

    if (writeSuccessful == QFileDevice::NoError) {
        updateTimestamp();
        confirmSavedEncoding();
        FileEncodingHistory::remember(path, diskEncoding);
        setSavePoint();

        // If this was a temporary file, make sure it is not any more
        setTemporary(false);

        emit saved();
    }

    return writeSuccessful;
}

void ScintillaNext::reload()
{
    if (!reloadFromDisk())
        emit fileReadFailed(lastFileError);
}

bool ScintillaNext::reloadFromDisk()
{
    // Refresh guesses without turning them into explicit per-file preferences.
    return reloadWithEncoding(hasUnknownEncoding() || detectedLegacyEncoding ? FileEncoding::Auto : diskEncoding);
}

bool ScintillaNext::hasDetachedPreview() const
{
    return hasUnknownEncoding() && (!isFile() || !QFileInfo::exists(fileInfo.filePath()));
}

bool ScintillaNext::reloadWithEncoding(FileEncoding::Type encoding)
{
    // If the source disappeared, the preview may be the only remaining copy.
    // Decode it in memory and require Save As rather than recreating the path.
    if (FileEncoding::isValid(encoding) && hasDetachedPreview()) {
        const auto raw = QByteArray::fromRawData(reinterpret_cast<const char *>(characterPointer()), textLength());
        QByteArray utf8;
        FileEncoding::Type actual;
        if (!FileEncoding::decode(raw, encoding, utf8, actual, lastFileError))
            return false;
        replaceDocument(utf8, actual, false, false);
        if (isFile())
            detachFileInfo(name);
        setTemporary(true);
        emit reloaded();
        emit encodingChanged();
        return true;
    }
    if (!isFile())
        return false;

    const int line = firstVisibleLine();
    const int caret = selectionNCaret(mainSelection());
    const int anchor = selectionNAnchor(mainSelection());

    QFile f(fileInfo.filePath());
    bool readSuccessful = readFromDisk(f, encoding);

    if (!readSuccessful) {
        return false;
    }

    updateTimestamp();
    setSavePoint();

    if (encoding != FileEncoding::Auto)
        FileEncodingHistory::remember(fileInfo.filePath(), diskEncoding);

    // If this was a temporary file, make sure it is not any more
    if (isTemporary())
        setTemporary(false);
    emit savePointChanged(canSaveToDisk());

    scrollVertical(line, 0);
    setSelection(caret, anchor);

    emit reloaded();
    emit encodingChanged();
    return true;
}

void ScintillaNext::omitModifications()
{
    // If file modifications will be omitted just update file timestamp
    // so pop-up will be displayed only once per file modifications.
    updateTimestamp();
    setTemporary(true);

    return;
}

QFileDevice::FileError ScintillaNext::saveAs(const QString &newFilePath)
{
    bool isRenamed = bufferType == ScintillaNext::New || fileInfo.canonicalFilePath() != newFilePath;

    emit aboutToSave();

    const QByteArray data = QByteArray::fromRawData((char*)characterPointer(), textLength());
    QFileDevice::FileError saveSuccessful = writeToDisk(data, newFilePath, fileEncoding, lastFileError);

    if (saveSuccessful == QFileDevice::NoError) {
        setFileInfo(newFilePath);
        confirmSavedEncoding();
        FileEncodingHistory::remember(newFilePath, diskEncoding);
        setSavePoint();

        // If this was a temporary file, make sure it is not any more
        setTemporary(false);

        emit saved();

        if (isRenamed) {
            emit renamed();
        }
    }

    return saveSuccessful;
}

QFileDevice::FileError ScintillaNext::saveCopyAs(const QString &filePath)
{
    const QByteArray data = QByteArray::fromRawData((char*)characterPointer(), textLength());
    const auto result = writeToDisk(data, filePath, fileEncoding, lastFileError);
    if (result == QFileDevice::NoError)
        FileEncodingHistory::remember(filePath, fileEncoding);
    return result;
}

QFileDevice::FileError ScintillaNext::saveSessionCopy(const QString &path)
{
    // Session snapshots preserve the internal bytes, including undecoded input.
    // They must not lose unsaved characters unrepresentable in the output codec.
    const QByteArray data = QByteArray::fromRawData((char*)characterPointer(), textLength());
    return writeBytes(data, path, lastFileError);
}

bool ScintillaNext::rename(const QString &newFilePath)
{
    emit aboutToSave();

    // Write out the buffer to the new path
    if (saveCopyAs(newFilePath) == QFileDevice::NoError) {
        // Remove the old file
        const QString oldPath = fileInfo.canonicalFilePath();
        const QString newPath = QFileInfo(newFilePath).canonicalFilePath();
        // A rename to the same file must not remove the file just written,
        // or its newly updated encoding history.
        if (QFileInfo(oldPath) != QFileInfo(newPath) && QFile::remove(oldPath))
            FileEncodingHistory::forget(oldPath);

        // Everything worked fine, so update the buffer's info
        setFileInfo(newFilePath);
        confirmSavedEncoding();
        setSavePoint();

        // If this was a temporary file, make sure it is not any more
        setTemporary(false);

        emit saved();

        emit renamed();

        return true;
    }

    return false;
}

ScintillaNext::FileStateChange ScintillaNext::checkFileForStateChange()
{
    if (bufferType == BufferType::New) {
        return FileStateChange::NoChange;
    }
    else if (bufferType == BufferType::File) {
        // refresh else exists() fails to notice missing file
        fileInfo.refresh();

        if (!fileInfo.exists()) {
            bufferType = BufferType::FileMissing;

            emit savePointChanged(false);

            return FileStateChange::Deleted;
        }

        // See if the timestamp changed
        if (modifiedTime != fileTimestamp()) {
            return FileStateChange::Modified;
        }
        else {
            return FileStateChange::NoChange;
        }
    }
    else if (bufferType == BufferType::FileMissing) {
        // See if it reappeared
        fileInfo.refresh();

        if (fileInfo.exists()) {
            bufferType = BufferType::File;

            return FileStateChange::Restored;
        }
        else {
            return FileStateChange::NoChange;
        }
    }

    qInfo("type() = %d", bufferType);
    Q_ASSERT(false);

    return FileStateChange::NoChange;
}

bool ScintillaNext::moveToTrash()
{
    if (QFile::exists(fileInfo.canonicalFilePath())) {
        QFile f(fileInfo.canonicalFilePath());

        return f.moveToTrash();
    }

    return false;
}

void ScintillaNext::toggleCommentSelection()
{
    ScintillaCommenter sc(this);
    sc.toggleSelection();
}

void ScintillaNext::commentLineSelection()
{
    ScintillaCommenter sc(this);
    sc.commentSelection();
}

void ScintillaNext::uncommentLineSelection()
{
    ScintillaCommenter sc(this);
    sc.uncommentSelection();
}

void ScintillaNext::convertIndentation(bool toTabs)
{
    if (readOnly())
        return;

    const auto tabSize = tabWidth();
    if (tabSize <= 0)
        return;

    const UndoAction ua(this);
    for (sptr_t line = 0; line < lineCount(); ++line) {
        const auto start = positionFromLine(line);
        const auto end = lineIndentPosition(line);
        if (start == end)
            continue;

        // Preserve visual indentation, including mixed tabs and spaces.
        const auto columns = lineIndentation(line);
        const QByteArray indentation = toTabs
            ? QByteArray(columns / tabSize, '\t') + QByteArray(columns % tabSize, ' ')
            : QByteArray(columns, ' ');

        if (textRange(start, end) == indentation)
            continue;

        setTargetRange(start, end);
        replaceTarget(indentation.length(), indentation.constData());
    }
    emit indentationConverted();
}

void ScintillaNext::removeDuplicateLines()
{
    QByteArray data = QByteArray::fromRawData((char*) characterPointer(), textLength());
    const QByteArray delim = eolString();

    auto lines = ByteArrayUtils::split(data, delim);
    int originalLineCount = lines.length();
    ByteArrayUtils::removeDuplicates(lines);

    if (originalLineCount == lines.length()){
        return; // No lines were removed
    }

    QByteArray result = ByteArrayUtils::join(lines, delim);

    const UndoAction ua(this);
    setTargetRange(0, textLength());
    replaceTarget(result.length(), result.constData());
}

void ScintillaNext::removeConsecutiveDuplicateLines()
{
    QByteArray data = QByteArray::fromRawData((char*) characterPointer(), textLength());
    const QByteArray delim = eolString();

    auto lines = ByteArrayUtils::split(data, delim);
    int originalLineCount = lines.length();
    ByteArrayUtils::removeConsecutiveDuplicates(lines);
    QByteArray result = ByteArrayUtils::join(lines, delim);

    if (originalLineCount == lines.length()){
        return; // No lines were removed
    }

    const UndoAction ua(this);
    setTargetRange(0, textLength());
    replaceTarget(result.length(), result.constData());
}

void ScintillaNext::dragEnterEvent(QDragEnterEvent *event)
{
    // Ignore all drag and drop events with urls and let the main application handle it
    if (event->mimeData()->hasUrls()) {
        return;
    }

    ScintillaEdit::dragEnterEvent(event);
}

void ScintillaNext::dropEvent(QDropEvent *event)
{
    // Ignore all drag and drop events with urls and let the main application handle it
    if (event->mimeData()->hasUrls()) {
        return;
    }

    ScintillaEdit::dropEvent(event);
}

bool ScintillaNext::readFromDisk(QFile &file, FileEncoding::Type encoding, bool sessionSnapshot)
{
    if (!file.open(QIODevice::ReadOnly)) {
        lastFileError = file.errorString();
        return false;
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        lastFileError = file.errorString();
        return false;
    }
    file.close();
    QByteArray utf8;
    FileEncoding::Type detected = FileEncoding::Utf8;
    if (sessionSnapshot) {
        utf8 = bytes;
        lastFileError.clear();
    }
    else if (!FileEncoding::decode(bytes, encoding, utf8, detected, lastFileError))
        return false;

    const bool guessed = encoding == FileEncoding::Auto &&
        (detected == FileEncoding::Gbk || detected == FileEncoding::ShiftJis);
    replaceDocument(utf8, detected, !QFileInfo(file).isWritable(), guessed);
    return true;
}

// Only replace the buffer after decoding succeeds, so a failed reopen leaves
// the current text, undo history and encoding intact.
void ScintillaNext::replaceDocument(const QByteArray &contents, FileEncoding::Type encoding, bool readOnly, bool detected)
{
    const QSignalBlocker blocker(this);
    setReadOnly(false);
    setUndoCollection(false);
    setCodePage(SC_CP_UTF8);
    clearAll();
    appendText(contents.size(), contents.constData());
    initializeDocument(encoding, readOnly, detected);
}

bool ScintillaNext::attachLoadedDocument(sptr_t document, const QFileInfo &source, FileEncoding::Type encoding,
                                         bool detected, const DocumentFormat &details)
{
    const QSignalBlocker blocker(this);
    setStatus(SC_STATUS_OK);
    setDocPointer(document);
    // SetDocPointer takes its own reference, so release the loader's reference.
    releaseDocument(document);
    if (status() != SC_STATUS_OK || docPointer() != document)
        return false;

    setCodePage(SC_CP_UTF8);
    initializeDocument(encoding, !source.isWritable(), detected);
    largeFile = true;
    format = details;
    formatDirty = false;
    // Keep the timestamp of the version we actually read.
    fileInfo = source;
    modifiedTime = source.lastModified();
    name = source.fileName();
    bufferType = BufferType::File;
    return true;
}

void ScintillaNext::initializeDocument(FileEncoding::Type encoding, bool readOnly, bool detected)
{
    emptyUndoBuffer();
    setUndoCollection(true);
    setSavePoint();
    fileEncoding = diskEncoding = encoding;
    formatDirty = true;
    detectedLegacyEncoding = detected;
    setReadOnly(hasUnknownEncoding() || readOnly);
}

QDateTime ScintillaNext::fileTimestamp()
{
    Q_ASSERT(bufferType != ScintillaNext::New);

    fileInfo.refresh();
    qInfo("%s last modified %s", qUtf8Printable(fileInfo.fileName()), qUtf8Printable(fileInfo.lastModified().toString()));
    return fileInfo.lastModified();
}

void ScintillaNext::updateTimestamp()
{
    modifiedTime = fileTimestamp();
}

void ScintillaNext::setFileInfo(const QString &filePath)
{
    fileInfo.setFile(filePath);
    fileInfo.makeAbsolute();

    Q_ASSERT(fileInfo.exists());

    name = fileInfo.fileName();
    bufferType = ScintillaNext::File;

    updateTimestamp();
}

void ScintillaNext::detachFileInfo(const QString &newName)
{
    bufferType = ScintillaNext::New;
    // renamed observers must see the new buffer type, not the old file path.
    setName(newName);
}

void ScintillaNext::setTemporary(bool temp)
{
    temporary = temp;

    // Fake this signal
    emit savePointChanged(temporary);
}
