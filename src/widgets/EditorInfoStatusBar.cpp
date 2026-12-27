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


#include "EditorInfoStatusBar.h"
#include "MainWindow.h"
#include "StatusLabel.h"


EditorInfoStatusBar::EditorInfoStatusBar(QMainWindow *window) :
    QStatusBar(window)
{
    // Set up the status bar
    docType = new StatusLabel();
    addWidget(docType, 1);

    docSize = new StatusLabel(200);
    addPermanentWidget(docSize, 0);

    docPos = new StatusLabel(250);
    addPermanentWidget(docPos, 0);

    auto addFormatLabel = [this](int width, auto menuRequested) {
        auto label = new StatusLabel(width);
        addPermanentWidget(label);
        label->setCursor(Qt::PointingHandCursor);
        label->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(label, &StatusLabel::customContextMenuRequested, this, [=, this](const QPoint &pos) {
            (this->*menuRequested)(label->mapToGlobal(pos));
        });
        connect(label, &StatusLabel::clicked, this, [=, this]() {
            (this->*menuRequested)(label->mapToGlobal(label->rect().topLeft()));
        });
        return label;
    };
    indentFormat = addFormatLabel(100, &EditorInfoStatusBar::customContextMenuRequestedForIndentLabel);
    eolFormat = addFormatLabel(120, &EditorInfoStatusBar::customContextMenuRequestedForEOLLabel);

    unicodeType = new StatusLabel(125);
    addPermanentWidget(unicodeType, 0);

    overType = new StatusLabel(25);
    addPermanentWidget(overType, 0);

    MainWindow *w = qobject_cast<MainWindow *>(window);

    connect(w, &MainWindow::editorActivated, this, &EditorInfoStatusBar::connectToEditor);
    formatTimer.setSingleShot(true);
    connect(&formatTimer, &QTimer::timeout, this, [this, w] {
        if (auto editor = w->currentEditor())
            updateFormat(editor);
    });

    connect(qobject_cast<StatusLabel*>(overType), &StatusLabel::clicked, w, [=, this]() {
        ScintillaNext *editor = w->currentEditor();
        editor->editToggleOvertype();
        updateOverType(editor);
    });
}

void EditorInfoStatusBar::refresh(ScintillaNext *editor)
{
    updateDocumentSize(editor);
    updateSelectionInfo(editor);
    updateLanguage(editor);
    updateFormat(editor);
    updateEncoding(editor);
    updateOverType(editor);
}

void EditorInfoStatusBar::connectToEditor(ScintillaNext *editor)
{
    // Remove any previous connections
    disconnect(editorUiUpdated);
    disconnect(indentationConverted);
    disconnect(documentLexerChanged);
    disconnect(documentEncodingChanged);

    // Connect to the new editor
    editorUiUpdated = connect(editor, &ScintillaNext::updateUi, this, &EditorInfoStatusBar::editorUpdated);
    indentationConverted = connect(editor, &ScintillaNext::indentationConverted, this, [this, editor] {
        updateFormat(editor);
    });
    documentLexerChanged = connect(editor, &ScintillaNext::lexerChanged, this, [this, editor] {
        updateLanguage(editor);
        updateFormat(editor);
    });
    documentEncodingChanged = connect(editor, &ScintillaNext::encodingChanged, this, [this, editor]() { updateEncoding(editor); });

    refresh(editor);
}

void EditorInfoStatusBar::editorUpdated(Scintilla::Update updated)
{
    ScintillaNext *editor = qobject_cast<ScintillaNext *>(sender());

    if (Scintilla::FlagSet(updated, Scintilla::Update::Text)) {
        updateDocumentSize(editor);
        // Debounce the scan without changing input settings as the user types.
        if (editor->needsFormatUpdate())
            formatTimer.start(editor->length() > 4 * 1024 * 1024 ? 1000 : 350);
    }

    if (Scintilla::FlagSet(updated, Scintilla::Update::Text) || Scintilla::FlagSet(updated, Scintilla::Update::Selection)) {
        updateSelectionInfo(editor);
    }
}

void EditorInfoStatusBar::updateDocumentSize(ScintillaNext *editor)
{
    QString sizeText = tr("Length: %L1    Lines: %L2").arg(editor->length()).arg(editor->lineCount());
    docSize->setText(sizeText);
}

void EditorInfoStatusBar::updateSelectionInfo(ScintillaNext *editor)
{
    QString selectionText;

    if (editor->selections() > 1) {
        selectionText = tr("Sel: N/A");
    }
    else {
        int start = editor->selectionStart();
        int end = editor->selectionEnd();
        int lines = editor->lineFromPosition(end) - editor->lineFromPosition(start);

        if (end > start)
            lines++;

        selectionText = tr("Sel: %L1 | %L2").arg(editor->countCharacters(start, end)).arg(lines);
    }

    const int pos = editor->currentPos();
    QString positionText = tr("Ln: %L1    Col: %L2    ").arg(editor->lineFromPosition(pos) + 1).arg(editor->column(pos) + 1);
    docPos->setText(positionText + selectionText);
}

void EditorInfoStatusBar::updateLanguage(ScintillaNext *editor)
{
    docType->setText(editor->largeFileMode() ? tr("Large file · %1").arg(editor->languageName) : editor->languageName);
    docType->setToolTip(editor->largeFileMode()
        ? tr("Large file mode disables syntax highlighting, folding, word wrap, automatic highlighting and completion.")
        : QString());
}


void EditorInfoStatusBar::updateFormat(ScintillaNext *editor)
{
    formatTimer.stop();
    if (editor->hasUnknownEncoding()) {
        indentFormat->hide();
        eolFormat->hide();
        return;
    }
    indentFormat->show();
    eolFormat->show();
    const auto &format = editor->documentFormat();
    const auto width = editor->indent() ? editor->indent() : editor->tabWidth();
    const auto indent = editor->useTabs() ? tr("Tabs (%1)").arg(editor->tabWidth()) : tr("Spaces (%1)").arg(width);
    indentFormat->setText(format.mixedIndentation(editor->tabWidth()) ? tr("Mixed indent") : indent);
    indentFormat->setToolTip(tr("New indentation: %1\nSpace-indented lines: %L2\nTab-indented lines: %L3\nLines with spaces before tabs: %L4")
        .arg(indent).arg(format.spaceLines).arg(format.tabLines).arg(format.irregularLines));

    const auto eol = ScintillaNext::eolModeToString(editor->eOLMode()).toUpper();
    if (format.mixedEols())
        eolFormat->setText(tr("Mixed EOL"));
    else {
        // Undo can restore the original bytes without changing Enter's mode.
        switch (format.eolMode == -1 ? editor->eOLMode() : format.eolMode) {
        case SC_EOL_CR:   eolFormat->setText(tr("Macintosh (CR)")); break;
        case SC_EOL_CRLF: eolFormat->setText(tr("Windows (CR LF)")); break;
        case SC_EOL_LF:   eolFormat->setText(tr("Unix (LF)")); break;
        }
    }
    eolFormat->setToolTip(tr("New lines: %1\nCRLF: %L2\nLF: %L3\nCR: %L4")
        .arg(eol).arg(format.crlf).arg(format.lf).arg(format.cr));
    if (!editor->readOnly()) {
        indentFormat->setToolTip(indentFormat->toolTip() + tr("\nClick to convert indentation."));
        eolFormat->setToolTip(eolFormat->toolTip() + tr("\nClick to convert line endings."));
    }
}

void EditorInfoStatusBar::updateEncoding(ScintillaNext *editor)
{
    const QString name = FileEncoding::name(editor->encoding());
    const bool detected = editor->encodingWasDetected() && editor->encoding() == editor->savedEncoding();
    unicodeType->setText(detected ? tr("%1 (auto)").arg(name) : name);
    unicodeType->setToolTip(detected
        ? tr("Detected automatically. If the text looks wrong, use Encoding > Reopen with Encoding.")
        : QString());
}

void EditorInfoStatusBar::updateOverType(ScintillaNext *editor)
{
    bool overtype = editor->overtype();
    if (overtype) {
        //: This is a short abbreviation to indicate characters will be replaced when typing
        overType->setText(tr("OVR"));
    }
    else {
        //: This is a short abbreviation to indicate characters will be inserted when typing
        overType->setText(tr("INS"));
    }
}
