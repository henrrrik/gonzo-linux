#include "backend.h"

#include "filepicker.h"
#include "highlighter.h"
#include "printer.h"
#include "theme.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QMetaObject>
#include <QProcess>
#include <QQuickTextDocument>
#include <QStringView>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <algorithm>
#include <cmath>

namespace {
constexpr int kAutoSaveDelayMs = 10000;
constexpr int kAutoSaveMaxWaitMs = 30000;
constexpr int kRecoveryDelayMs = 2000;
constexpr int kRecoveryMaxWaitMs = 10000;

// Exact UTF-8 byte length of a UTF-16 slice without allocating a QByteArray.
qint64 utf8ByteLength(QStringView view) {
    const QChar *data = view.constData();
    const qsizetype len = view.size();
    qint64 bytes = 0;
    for (qsizetype i = 0; i < len; ++i) {
        const ushort c = data[i].unicode();
        if (c < 0x80) {
            bytes += 1;
        } else if (c < 0x800) {
            bytes += 2;
        } else if (c >= 0xD800 && c <= 0xDBFF && i + 1 < len) {
            const ushort low = data[i + 1].unicode();
            if (low >= 0xDC00 && low <= 0xDFFF) {
                bytes += 4;
                ++i;
            } else {
                bytes += 3;
            }
        } else {
            bytes += 3;
        }
    }
    return bytes;
}

QByteArray serializeUtf8(const QString &text, bool usesCrlf) {
    if (!usesCrlf)
        return text.toUtf8();
    QString out = text;
    out.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
    return out.toUtf8();
}

// Extract text from QTextDocument without toPlainText()'s NBSP->space rewrite.
QString rawDocumentText(const QTextDocument *doc) {
    if (!doc)
        return {};
    QString raw = doc->toRawText();
    raw.replace(QChar(0x2029), QLatin1Char('\n'));
    raw.replace(QChar(0x2028), QLatin1Char('\n'));
    return raw;
}
} // namespace

Backend::Backend(Theme *theme, FilePicker *filePicker, Printer *printer,
                 const QString &stateDirectory, const QString &configDirectory,
                 const QStringList &spellSearchDirs, const QString &initialLanguage,
                 QObject *parent)
    : QObject(parent),
      m_theme(theme),
      m_filePicker(filePicker),
      m_printer(printer),
      m_store(stateDirectory),
      m_settings(configDirectory),
      m_spellChecker(std::make_unique<SpellChecker>(initialLanguage, spellSearchDirs)),
      m_statusText(tr("Markdown")) {
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_fontFamily = fixed.family().isEmpty() ? QStringLiteral("monospace") : fixed.family();

    const AppSettings loaded = m_settings.load(kDefaultFontSize, kMinFontSize, kMaxFontSize);
    m_fontSize = loaded.fontSize;
    m_spellCheckEnabled = loaded.spellCheckEnabled;
    updateColumnWidth();
    m_recentFiles = m_store.recentFiles();

    // Serialize background autosave and disk-watch I/O on a single worker thread.
    m_ioPool.setMaxThreadCount(1);

    m_autoSaveTimer.setSingleShot(true);
    connect(&m_autoSaveTimer, &QTimer::timeout, this, &Backend::handleAutoSaveTimer);

    m_recoveryTimer.setSingleShot(true);
    connect(&m_recoveryTimer, &QTimer::timeout, this, &Backend::handleRecoveryTimer);

    m_fileCheckTimer.setSingleShot(true);
    m_fileCheckTimer.setInterval(120);
    connect(&m_fileWatcher, &QFileSystemWatcher::fileChanged, this, [this] { m_fileCheckTimer.start(); });
    connect(&m_fileWatcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_fileCheckTimer.start(); });
    connect(&m_fileCheckTimer, &QTimer::timeout, this, &Backend::handleWatchedFileChanged);

    if (m_theme)
        connect(m_theme, &Theme::changed, this, &Backend::handleThemeChanged);

    if (m_filePicker) {
        connect(m_filePicker, &FilePicker::openSelected, this, &Backend::handlePickerOpenSelected);
        connect(m_filePicker, &FilePicker::saveSelected, this, &Backend::handlePickerSaveSelected);
        connect(m_filePicker, &FilePicker::cancelled, this, &Backend::handlePickerCancelled);
        connect(m_filePicker, &FilePicker::failed, this, &Backend::handlePickerFailed);
    }

    if (m_printer) {
        connect(m_printer, &Printer::printSucceeded, this, [this] { setStatus(tr("Printed")); });
        connect(m_printer, &Printer::printCancelled, this, [this] { setStatus(tr("Markdown")); });
        connect(m_printer, &Printer::printFailed, this, [this](const QString &msg) { setStatus(msg, true); });
    }
}

Backend::~Backend() {
    m_alive->store(false);
    m_ioPool.waitForDone();
    m_settings.flush();
    if (!m_modified)
        m_store.clearRecoveryDraft();
}

QString Backend::unsavedPromptText() const {
    if (m_pendingAction == PendingAction::OpenDialog || m_pendingAction == PendingAction::OpenPath)
        return tr("Save changes to %1 before opening another document?").arg(fileName());
    return tr("Save changes to %1 before closing?").arg(fileName());
}

void Backend::waitForBackgroundIo() {
    m_ioPool.waitForDone();
}

QString Backend::fileName() const {
    if (m_filePath.isEmpty())
        return tr("Untitled");
    return QFileInfo(m_filePath).fileName();
}

QString Backend::displayTitle() const {
    const QString prefix = m_modified ? QStringLiteral("• ") : QString();
    return prefix + fileName() + QStringLiteral(" — Gonzo");
}

void Backend::updateColumnWidth() {
    // Match gonzo-mac's ~65-character centered writing column.
    const QFontMetricsF fm(baseFont());
    const qreal charWidth = fm.horizontalAdvance(QLatin1Char('M'));
    const qreal measured = charWidth > 0.0 ? charWidth * 65.0 : m_fontSize * 0.6 * 65.0;
    m_columnWidth = std::round(measured);
}

void Backend::emitMetricsSignals() {
    const int words = m_metrics.wordCount();
    if (words != m_lastWordCount) {
        m_lastWordCount = words;
        emit wordCountChanged();
    }
    if (m_utf8Bytes != m_lastUtf8Bytes) {
        m_lastUtf8Bytes = m_utf8Bytes;
        emit utf8BytesChanged();
    }
}

QString Backend::documentText() const {
    return m_document ? m_cachedText : QString();
}

QTextDocument *Backend::textDocument() const {
    return m_document;
}

MarkdownHighlighter *Backend::highlighter() const {
    return m_highlighter;
}

QFont Backend::baseFont() const {
    QFont f(m_fontFamily);
    f.setStyleHint(QFont::Monospace);
    f.setPointSizeF(m_fontSize);
    return f;
}

void Backend::attachDocument(QQuickTextDocument *quickDoc) {
    if (!quickDoc)
        return;
    attachQTextDocument(quickDoc->textDocument());
}

void Backend::attachQTextDocument(QTextDocument *doc) {
    if (!doc || m_document == doc)
        return;

    if (m_document)
        disconnect(m_document, nullptr, this, nullptr);

    m_document = doc;
    m_document->setDocumentMargin(0);
    m_document->setDefaultFont(baseFont());

    m_highlighter = new MarkdownHighlighter(nullptr);
    m_highlighter->setParent(m_document);
    m_highlighter->setBaseFont(baseFont());
    if (m_theme)
        m_highlighter->setTheme(m_theme);
    m_highlighter->setSpellChecker(m_spellChecker.get(), spellCheckEnabled());

    connect(m_document, &QTextDocument::contentsChange, this, &Backend::handleContentsChange);
    connect(m_document, &QTextDocument::contentsChanged, this, &Backend::handleContentsChanged);

    if (!m_cachedText.isEmpty()) {
        loadTextIntoDocument(m_cachedText);
    } else {
        applyBlockMargins();
        m_highlighter->setDocument(m_document);
    }
}

void Backend::loadTextIntoDocument(const QString &text, qint64 knownUtf8Bytes) {
    m_cachedText = EditorCommands::normalize(text);
    m_metrics.reset(m_cachedText);
    m_utf8Bytes = (knownUtf8Bytes >= 0 && m_cachedText.size() == text.size())
        ? knownUtf8Bytes
        : utf8ByteLength(m_cachedText);

    if (m_document) {
        m_loading = true;
        // Detach highlighter while loading and applying block margins so the
        // document is highlighted exactly once instead of three times.
        if (m_highlighter)
            m_highlighter->setDocument(nullptr);

        m_document->setUndoRedoEnabled(false);
        m_document->setPlainText(m_cachedText);
        m_document->setDefaultFont(baseFont());
        applyBlockMargins();
        m_document->setUndoRedoEnabled(true);
        m_document->clearUndoRedoStacks();
        m_document->setModified(false);

        if (m_highlighter)
            m_highlighter->setDocument(m_document);
        m_loading = false;
    }

    if (m_search.isActive())
        refreshSearchMatches(0);
    emitMetricsSignals();
}

void Backend::applyBlockMargins() {
    if (!m_document)
        return;
    const bool wasLoading = m_loading;
    m_loading = true;
    const bool undoEnabled = m_document->isUndoRedoEnabled();
    m_document->setUndoRedoEnabled(false);

    QTextBlockFormat blockFmt;
    blockFmt.setLineHeight(155.0, QTextBlockFormat::ProportionalHeight);
    blockFmt.setBottomMargin(2.0);
    QTextCursor cursor(m_document);
    cursor.select(QTextCursor::Document);
    cursor.mergeBlockFormat(blockFmt);

    m_document->setUndoRedoEnabled(undoEnabled);
    m_loading = wasLoading;
}

void Backend::applyZoomFont() {
    updateColumnWidth();
    if (!m_document)
        return;
    // Proportional line height and bottom margin do not depend on font size,
    // so zoom never touches block formats or setUndoRedoEnabled (preserving Undo).
    const QFont f = baseFont();
    m_document->setDefaultFont(f);
    if (m_highlighter)
        m_highlighter->setBaseFont(f);
}

void Backend::scheduleDirtyTimers() {
    // Enforce max-wait ceilings so continuous typing without pauses still
    // persists recovery drafts (<=10 s) and autosaves (<=30 s).
    if (!m_recoveryFirstDirty.isValid())
        m_recoveryFirstDirty.start();
    const int recoveryRemaining = std::max(0, kRecoveryMaxWaitMs - static_cast<int>(m_recoveryFirstDirty.elapsed()));
    m_recoveryTimer.start(std::min(kRecoveryDelayMs, recoveryRemaining));

    if (!m_filePath.isEmpty() && !m_autoSaveSuspended && !m_conflictPending) {
        if (!m_autoSaveFirstDirty.isValid())
            m_autoSaveFirstDirty.start();
        const int autoRemaining = std::max(0, kAutoSaveMaxWaitMs - static_cast<int>(m_autoSaveFirstDirty.elapsed()));
        m_autoSaveTimer.start(std::min(kAutoSaveDelayMs, autoRemaining));
    }
}

void Backend::handleContentsChange(int position, int charsRemoved, int charsAdded) {
    if (m_loading || !m_document)
        return;
    if (charsRemoved == 0 && charsAdded == 0) {
        // Format-only changes (e.g. QSyntaxHighlighter) still emit contentsChanged()
        // afterward; mark as handled so handleContentsChanged() does not treat them
        // as a bulk text replacement.
        m_handledContentsChange = true;
        return;
    }
    m_handledContentsChange = true;

    QString inserted;
    if (charsAdded > 0) {
        QTextCursor cursor(m_document);
        const int docLen = m_document->characterCount() - 1;
        const int safePos = std::clamp(position, 0, std::max(0, docLen));
        const int safeEnd = std::clamp(safePos + charsAdded, safePos, std::max(0, docLen));
        cursor.setPosition(safePos);
        cursor.setPosition(safeEnd, QTextCursor::KeepAnchor);
        inserted = cursor.selectedText();
        inserted.replace(QChar(0x2029), QLatin1Char('\n'));
        inserted.replace(QChar(0x2028), QLatin1Char('\n'));
    }

    const int docLen = std::max(0, m_document->characterCount() - 1);
    const bool incrementalValid = position >= 0
        && charsRemoved >= 0
        && position + charsRemoved <= m_cachedText.size()
        && m_cachedText.size() - charsRemoved + inserted.size() == docLen;

    QString removedText;
    if (incrementalValid) {
        const qint64 removedBytes = charsRemoved > 0
            ? utf8ByteLength(QStringView(m_cachedText).sliced(position, charsRemoved))
            : 0;
        const qint64 addedBytes = !inserted.isEmpty() ? utf8ByteLength(inserted) : 0;
        if (m_utf8Bytes + addedBytes - removedBytes > DocumentStore::kMaxFileBytes && charsRemoved > 0)
            removedText = m_cachedText.mid(position, charsRemoved);
        m_cachedText.replace(position, charsRemoved, inserted);
        m_utf8Bytes += addedBytes - removedBytes;
        m_metrics.applyEdit(m_cachedText, position, charsRemoved, static_cast<int>(inserted.size()));
    } else {
        const QString prevText = m_cachedText;
        const QString nextText = rawDocumentText(m_document);
        const qint64 nextBytes = utf8ByteLength(nextText);
        if (nextBytes > DocumentStore::kMaxFileBytes && !m_revertingOversized) {
            m_revertingOversized = true;
            setStatus(tr("This document exceeds Gonzo's 16 MB limit."), true);
            QMetaObject::invokeMethod(this, [this, prevText] {
                if (m_document) {
                    m_loading = true;
                    if (m_highlighter)
                        m_highlighter->setDocument(nullptr);
                    const bool undoEnabled = m_document->isUndoRedoEnabled();
                    m_document->setUndoRedoEnabled(false);
                    m_document->setPlainText(prevText);
                    applyBlockMargins();
                    m_document->setUndoRedoEnabled(undoEnabled);
                    if (m_highlighter)
                        m_highlighter->setDocument(m_document);
                    m_loading = false;
                }
                m_revertingOversized = false;
            }, Qt::QueuedConnection);
            return;
        }
        m_cachedText = nextText;
        m_utf8Bytes = nextBytes;
        m_metrics.reset(m_cachedText);
    }

    if (m_utf8Bytes > DocumentStore::kMaxFileBytes && !m_revertingOversized) {
        m_revertingOversized = true;
        setStatus(tr("This document exceeds Gonzo's 16 MB limit."), true);
        const int removePos = position;
        const int removeLen = static_cast<int>(inserted.size());
        // Revert only the offending edit (restoring any replaced selection)
        // instead of undo(), which would wipe an entire coalesced typing run.
        QMetaObject::invokeMethod(this, [this, removePos, removeLen, removedText] {
            if (m_document) {
                const int maxPos = std::max(0, m_document->characterCount() - 1);
                const int s = std::clamp(removePos, 0, maxPos);
                const int e = std::clamp(removePos + removeLen, s, maxPos);
                QTextCursor cursor(m_document);
                cursor.beginEditBlock();
                cursor.setPosition(s);
                cursor.setPosition(e, QTextCursor::KeepAnchor);
                cursor.insertText(removedText);
                cursor.endEditBlock();
            }
            m_revertingOversized = false;
        }, Qt::QueuedConnection);
        return;
    }

    if (m_revertingOversized) {
        // Keep cached metrics and search aligned with the reverted text without
        // clearing the 16 MB error status or marking an unmodified document dirty.
        emitMetricsSignals();
        if (m_search.isActive() && !m_batchReplacing) {
            if (incrementalValid) {
                m_search.updateForEdit(m_cachedText, position, charsRemoved, static_cast<int>(inserted.size()));
                syncSearchHighlight();
                emit searchChanged();
            } else {
                refreshSearchMatches(position, true);
            }
        }
        return;
    }

    ++m_editRevision;
    emitMetricsSignals();
    setModified(true);
    if (!m_conflictPending)
        setStatus(tr("Markdown"));

    scheduleDirtyTimers();

    if (m_search.isActive() && !m_batchReplacing) {
        if (incrementalValid) {
            m_search.updateForEdit(m_cachedText, position, charsRemoved, static_cast<int>(inserted.size()));
            syncSearchHighlight();
            emit searchChanged();
        } else {
            refreshSearchMatches(position, true);
        }
    }
}

void Backend::handleContentsChanged() {
    if (m_loading || m_revertingOversized || !m_document)
        return;
    const int docLen = std::max(0, m_document->characterCount() - 1);
    if (m_handledContentsChange && m_cachedText.size() == docLen) {
        m_handledContentsChange = false;
        return;
    }
    m_handledContentsChange = false;

    // Fallback for bulk QTextDocument operations like setPlainText()/clear()
    // that emit contentsChanged() without contentsChange(pos, removed, added).
    const QString nextText = rawDocumentText(m_document);
    if (nextText == m_cachedText)
        return;
    const qint64 nextBytes = utf8ByteLength(nextText);
    if (nextBytes > DocumentStore::kMaxFileBytes) {
        const QString prevText = m_cachedText;
        m_revertingOversized = true;
        setStatus(tr("This document exceeds Gonzo's 16 MB limit."), true);
        QMetaObject::invokeMethod(this, [this, prevText] {
            if (m_document) {
                m_loading = true;
                if (m_highlighter)
                    m_highlighter->setDocument(nullptr);
                const bool undoEnabled = m_document->isUndoRedoEnabled();
                m_document->setUndoRedoEnabled(false);
                m_document->setPlainText(prevText);
                applyBlockMargins();
                m_document->setUndoRedoEnabled(undoEnabled);
                if (m_highlighter)
                    m_highlighter->setDocument(m_document);
                m_loading = false;
            }
            m_revertingOversized = false;
        }, Qt::QueuedConnection);
        return;
    }
    m_cachedText = nextText;
    m_utf8Bytes = nextBytes;
    m_metrics.reset(m_cachedText);
    ++m_editRevision;
    emitMetricsSignals();
    setModified(true);
    if (!m_conflictPending)
        setStatus(tr("Markdown"));
    scheduleDirtyTimers();
    if (m_search.isActive() && !m_batchReplacing)
        refreshSearchMatches(0, false);
}

void Backend::handleThemeChanged() {
    if (m_highlighter && m_theme)
        m_highlighter->setTheme(m_theme);
}

void Backend::setStatus(const QString &text, bool isError) {
    if (m_statusText == text && m_statusIsError == isError)
        return;
    m_statusText = text;
    m_statusIsError = isError;
    emit statusChanged();
}

void Backend::setModified(bool modified) {
    if (m_modified == modified)
        return;
    m_modified = modified;
    if (!m_modified) {
        m_recoveryFirstDirty.invalidate();
        m_autoSaveFirstDirty.invalidate();
    }
    emit modifiedChanged();
    emit documentChanged();
}

void Backend::newWindow() {
    const QString exe = QCoreApplication::applicationFilePath();
    if (!QProcess::startDetached(exe, {}))
        setStatus(tr("Could not open a new window."), true);
}

void Backend::setPendingAction(PendingAction action, const QString &openPath) {
    m_pendingAction = action;
    m_pendingOpenPath = openPath;
    emit pendingActionChanged();
}

void Backend::openDialog() {
    if (m_modified) {
        setPendingAction(PendingAction::OpenDialog);
        emit unsavedChangesRequested();
        return;
    }
    openDialogNow();
}

void Backend::openDialogNow() {
    if (!m_filePicker) {
        setStatus(tr("File chooser is unavailable."), true);
        return;
    }
    const QString folder = m_filePath.isEmpty() ? QDir::homePath() : QFileInfo(m_filePath).absolutePath();
    m_filePicker->openDocument(folder);
}

bool Backend::openFile(const QString &path, bool force) {
    if (m_modified && !force) {
        setPendingAction(PendingAction::OpenPath, path);
        emit unsavedChangesRequested();
        return false;
    }
    return openFileNow(path);
}

bool Backend::openFileNow(const QString &path) {
    const ReadFileResult res = DocumentStore::readFile(path);
    if (!res.ok) {
        setStatus(res.error, true);
        return false;
    }

    unwatchCurrentFile();
    ++m_ioGeneration;
    m_ioPool.waitForDone();
    m_autoSaveTimer.stop();
    m_recoveryTimer.stop();
    m_autoSaveFirstDirty.invalidate();
    m_recoveryFirstDirty.invalidate();
    m_store.clearRecoveryDraft();

    m_filePath = res.resolvedPath;
    m_usesCrlf = res.text.contains(QStringLiteral("\r\n"));
    m_baselineSha256 = res.sha256;
    m_recordedBaseline = res.sha256;
    m_hasConflictBaseline = true;
    m_conflictPending = false;
    m_autoSaveSuspended = false;
    recordFileStat(m_filePath);

    loadTextIntoDocument(res.text, res.utf8Bytes);
    setModified(false);
    setStatus(tr("Markdown"));

    m_store.addRecentFile(m_filePath);
    m_recentFiles = m_store.recentFiles();
    watchCurrentFile();

    emit conflictChanged();
    emit recentFilesChanged();
    emit documentChanged();
    emit pendingActionChanged();
    emit selectionRequested(0, 0);
    return true;
}

bool Backend::openOrStartFile(const QString &path) {
    if (path.isEmpty())
        return false;
    const QFileInfo info(path);
    if (info.exists())
        return openFileNow(path);

    unwatchCurrentFile();
    ++m_ioGeneration;
    m_ioPool.waitForDone();
    m_autoSaveTimer.stop();
    m_recoveryTimer.stop();
    m_autoSaveFirstDirty.invalidate();
    m_recoveryFirstDirty.invalidate();
    m_store.clearRecoveryDraft();
    setPendingAction(PendingAction::None);

    m_filePath = DocumentStore::resolveTargetPath(path);
    m_usesCrlf = false;
    m_baselineSha256.clear();
    m_recordedBaseline.clear();
    m_hasConflictBaseline = false;
    m_knownFileSize = -1;
    m_knownFileMtimeMs = -1;
    m_conflictPending = false;
    m_autoSaveSuspended = false;
    loadTextIntoDocument(QString(), 0);
    setModified(false);
    setStatus(tr("Markdown"));
    emit conflictChanged();
    emit documentChanged();
    return true;
}

QByteArray Backend::serializedBytes() const {
    return serializeUtf8(m_cachedText, m_usesCrlf);
}

void Backend::recordFileStat(const QString &path) {
    const QFileInfo info(path);
    if (info.exists()) {
        m_knownFileSize = info.size();
        m_knownFileMtimeMs = info.lastModified().toMSecsSinceEpoch();
    } else {
        m_knownFileSize = -1;
        m_knownFileMtimeMs = -1;
    }
}

bool Backend::save() {
    if (m_filePath.isEmpty()) {
        saveAsDialog();
        return false;
    }
    return saveToPath(m_filePath, false);
}

void Backend::saveAsDialog() {
    if (!m_filePicker) {
        setStatus(tr("File chooser is unavailable."), true);
        return;
    }
    const QUrl suggested = m_filePath.isEmpty()
        ? QUrl::fromLocalFile(QDir::homePath() + QStringLiteral("/Untitled.md"))
        : QUrl::fromLocalFile(m_filePath);
    m_filePicker->saveDocument(suggested);
}

bool Backend::saveToPath(const QString &path, bool isSaveAs) {
    const QByteArray utf8 = serializedBytes();
    const bool checkConflict = !isSaveAs && m_hasConflictBaseline;

    unwatchCurrentFile();
    ++m_ioGeneration;
    // Wait for any in-flight background autosave so it cannot overwrite this save.
    m_ioPool.waitForDone();
    const WriteFileResult res = DocumentStore::writeFile(
        path, utf8, checkConflict ? m_baselineSha256 : QByteArray(), checkConflict);

    if (!res.ok) {
        if (!m_filePath.isEmpty())
            watchCurrentFile();
        if (res.conflict) {
            m_conflictPending = true;
            m_autoSaveSuspended = true;
            m_autoSaveTimer.stop();
            m_autoSaveFirstDirty.invalidate();
            emit conflictChanged();
            setStatus(res.error, true);
            emit externalChangeDetected(false, m_modified);
        } else {
            setStatus(res.error, true);
        }
        m_resumePendingAfterSave = false;
        return false;
    }

    m_filePath = res.resolvedPath;
    m_baselineSha256 = res.sha256;
    m_recordedBaseline = res.sha256;
    m_hasConflictBaseline = true;
    m_conflictPending = false;
    m_autoSaveSuspended = false;
    m_autoSaveTimer.stop();
    m_recoveryTimer.stop();
    m_autoSaveFirstDirty.invalidate();
    m_recoveryFirstDirty.invalidate();
    m_store.clearRecoveryDraft();
    recordFileStat(m_filePath);

    setModified(false);
    setStatus(tr("Saved"));
    m_store.addRecentFile(m_filePath);
    m_recentFiles = m_store.recentFiles();
    watchCurrentFile();

    emit conflictChanged();
    emit recentFilesChanged();
    emit documentChanged();

    if (m_resumePendingAfterSave) {
        m_resumePendingAfterSave = false;
        executePendingAction();
    }
    return true;
}

bool Backend::revertToSaved() {
    if (m_filePath.isEmpty())
        return false;
    return openFileNow(m_filePath);
}

void Backend::keepLocalVersion() {
    m_conflictPending = false;
    m_autoSaveSuspended = true;
    emit conflictChanged();
    setStatus(tr("Use Save As to keep your edits in another file."));
}

void Backend::printDocument() {
    if (!m_printer) {
        setStatus(tr("Printing is unavailable."), true);
        return;
    }
    m_printer->printMarkdownSource(fileName(), m_cachedText);
}

void Backend::requestClose() {
    if (!m_modified) {
        m_ioPool.waitForDone();
        m_store.clearRecoveryDraft();
        emit closeApproved();
        return;
    }
    setPendingAction(PendingAction::Close);
    emit unsavedChangesRequested();
}

void Backend::executePendingAction() {
    const PendingAction action = m_pendingAction;
    const QString openPath = m_pendingOpenPath;
    setPendingAction(PendingAction::None);

    switch (action) {
    case PendingAction::Close:
        emit closeApproved();
        break;
    case PendingAction::OpenDialog:
        openDialogNow();
        break;
    case PendingAction::OpenPath:
        if (!openPath.isEmpty())
            openFileNow(openPath);
        break;
    case PendingAction::None:
        break;
    }
}

void Backend::confirmDiscardAndProceed() {
    m_resumePendingAfterSave = false;
    m_autoSaveTimer.stop();
    m_recoveryTimer.stop();
    m_autoSaveFirstDirty.invalidate();
    m_recoveryFirstDirty.invalidate();
    m_ioPool.waitForDone();
    m_store.clearRecoveryDraft();
    setModified(false);
    executePendingAction();
}

void Backend::confirmSaveAndProceed() {
    m_resumePendingAfterSave = true;
    if (m_filePath.isEmpty()) {
        saveAsDialog();
    } else {
        save();
    }
}

void Backend::cancelPendingAction() {
    setPendingAction(PendingAction::None);
    m_resumePendingAfterSave = false;
}

bool Backend::checkSizeDelta(int removeStart, int removeLen, const QString &replacement) {
    const int safeStart = std::clamp(removeStart, 0, static_cast<int>(m_cachedText.size()));
    const int safeLen = std::clamp(removeLen, 0, static_cast<int>(m_cachedText.size()) - safeStart);
    const qint64 removedBytes = safeLen > 0
        ? utf8ByteLength(QStringView(m_cachedText).sliced(safeStart, safeLen))
        : 0;
    const qint64 addedBytes = utf8ByteLength(replacement);
    if (m_utf8Bytes - removedBytes + addedBytes > DocumentStore::kMaxFileBytes) {
        setStatus(tr("This document exceeds Gonzo's 16 MB limit."), true);
        return false;
    }
    return true;
}

QVariantMap Backend::applyMutation(const TextMutation &mutation) {
    QVariantMap out;
    out.insert(QStringLiteral("handled"), false);
    if (!m_document)
        return out;
    if (!checkSizeDelta(mutation.range.start, mutation.range.length, mutation.replacement))
        return out;

    const int docLen = std::max(0, m_document->characterCount() - 1);
    const int start = std::clamp(mutation.range.start, 0, docLen);
    const int end = std::clamp(mutation.range.end(), start, docLen);

    QTextCursor cursor(m_document);
    cursor.beginEditBlock();
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    cursor.insertText(mutation.replacement);
    cursor.endEditBlock();

    const int selStart = std::clamp(mutation.selection.start, 0, static_cast<int>(m_cachedText.size()));
    const int selEnd = std::clamp(mutation.selection.end(), selStart, static_cast<int>(m_cachedText.size()));
    out.insert(QStringLiteral("handled"), true);
    out.insert(QStringLiteral("selectionStart"), selStart);
    out.insert(QStringLiteral("selectionEnd"), selEnd);
    emit selectionRequested(selStart, selEnd);
    return out;
}

QVariantMap Backend::handleReturn(int selStart, int selEnd, bool shiftPressed) {
    const int s = std::clamp(std::min(selStart, selEnd), 0, static_cast<int>(m_cachedText.size()));
    const int e = std::clamp(std::max(selStart, selEnd), s, static_cast<int>(m_cachedText.size()));
    const TextRange para = m_metrics.paragraphRange(m_cachedText, TextRange{s, 0});
    const TextMutation mutation = EditorCommands::newline(
        m_cachedText, TextRange{s, e - s}, shiftPressed, para);
    return applyMutation(mutation);
}

QVariantMap Backend::handleBackspace(int selStart, int selEnd) {
    const int s = std::clamp(std::min(selStart, selEnd), 0, static_cast<int>(m_cachedText.size()));
    const int e = std::clamp(std::max(selStart, selEnd), s, static_cast<int>(m_cachedText.size()));
    const auto mutation = EditorCommands::deleteBackward(m_cachedText, TextRange{s, e - s});
    if (!mutation.has_value())
        return {{QStringLiteral("handled"), false}};
    return applyMutation(*mutation);
}

QVariantMap Backend::applyBold(int selStart, int selEnd) {
    const int s = std::clamp(std::min(selStart, selEnd), 0, static_cast<int>(m_cachedText.size()));
    const int e = std::clamp(std::max(selStart, selEnd), s, static_cast<int>(m_cachedText.size()));
    return applyMutation(EditorCommands::wrap(m_cachedText, TextRange{s, e - s}, QStringLiteral("**")));
}

QVariantMap Backend::applyItalic(int selStart, int selEnd) {
    const int s = std::clamp(std::min(selStart, selEnd), 0, static_cast<int>(m_cachedText.size()));
    const int e = std::clamp(std::max(selStart, selEnd), s, static_cast<int>(m_cachedText.size()));
    return applyMutation(EditorCommands::wrap(m_cachedText, TextRange{s, e - s}, QStringLiteral("*")));
}

QVariantMap Backend::applyLink(int selStart, int selEnd) {
    const int s = std::clamp(std::min(selStart, selEnd), 0, static_cast<int>(m_cachedText.size()));
    const int e = std::clamp(std::max(selStart, selEnd), s, static_cast<int>(m_cachedText.size()));
    std::optional<QString> dest;
    if (const QClipboard *cb = QGuiApplication::clipboard())
        dest = EditorCommands::linkDestination(cb->text());
    return applyMutation(EditorCommands::link(m_cachedText, TextRange{s, e - s}, dest));
}

QVariantMap Backend::handlePaste(int selStart, int selEnd) {
    const QClipboard *cb = QGuiApplication::clipboard();
    if (!cb)
        return {{QStringLiteral("handled"), false}};
    const QString text = cb->text();
    if (text.isEmpty())
        return {{QStringLiteral("handled"), true},
                {QStringLiteral("selectionStart"), selStart},
                {QStringLiteral("selectionEnd"), selEnd}};

    if (text.size() > DocumentStore::kMaxFileBytes) {
        setStatus(tr("This document exceeds Gonzo's 16 MB limit."), true);
        return {{QStringLiteral("handled"), true},
                {QStringLiteral("selectionStart"), selStart},
                {QStringLiteral("selectionEnd"), selEnd}};
    }

    const int s = std::clamp(std::min(selStart, selEnd), 0, static_cast<int>(m_cachedText.size()));
    const int e = std::clamp(std::max(selStart, selEnd), s, static_cast<int>(m_cachedText.size()));
    if (e > s) {
        if (const auto dest = EditorCommands::linkDestination(text); dest.has_value())
            return applyMutation(EditorCommands::link(m_cachedText, TextRange{s, e - s}, dest));
    }

    const QString normalized = EditorCommands::normalize(text);
    const TextMutation mutation{
        TextRange{s, e - s},
        normalized,
        TextRange{s + static_cast<int>(normalized.size()), 0}
    };
    return applyMutation(mutation);
}

void Backend::increaseTextSize() {
    const qreal next = std::min(kMaxFontSize, m_fontSize + 1.0);
    if (next == m_fontSize)
        return;
    m_fontSize = next;
    applyZoomFont();
    scheduleSaveSettings();
    emit typographyChanged();
}

void Backend::decreaseTextSize() {
    const qreal next = std::max(kMinFontSize, m_fontSize - 1.0);
    if (next == m_fontSize)
        return;
    m_fontSize = next;
    applyZoomFont();
    scheduleSaveSettings();
    emit typographyChanged();
}

void Backend::resetTextSize() {
    if (m_fontSize == kDefaultFontSize)
        return;
    m_fontSize = kDefaultFontSize;
    applyZoomFont();
    scheduleSaveSettings();
    emit typographyChanged();
}

void Backend::syncSearchHighlight() {
    if (m_highlighter)
        m_highlighter->setSearch(m_search.query(), m_search.currentMatchStart());
}

void Backend::refreshSearchMatches(int anchorPos, bool keepIndex) {
    m_search.refresh(m_cachedText, anchorPos, keepIndex);
    syncSearchHighlight();
    emit searchChanged();
}

QVariantMap Backend::setSearchQuery(const QString &query, int fromPos) {
    m_search.setQuery(query, m_cachedText, fromPos);
    syncSearchHighlight();
    emit searchChanged();
    return m_search.currentMatchMap();
}

QVariantMap Backend::findNext(int fromPos) {
    if (m_search.matchCount() == 0)
        return m_search.currentMatchMap();
    m_search.stepNext(m_cachedText, fromPos);
    syncSearchHighlight();
    emit searchChanged();
    return m_search.currentMatchMap();
}

QVariantMap Backend::findPrevious(int fromPos) {
    if (m_search.matchCount() == 0)
        return m_search.currentMatchMap();
    m_search.stepPrevious(m_cachedText, fromPos);
    syncSearchHighlight();
    emit searchChanged();
    return m_search.currentMatchMap();
}

QString Backend::selectionForFind(int selStart, int selEnd) const {
    const int s = std::clamp(std::min(selStart, selEnd), 0, static_cast<int>(m_cachedText.size()));
    const int e = std::clamp(std::max(selStart, selEnd), s, static_cast<int>(m_cachedText.size()));
    if (e <= s)
        return {};
    QString selected = m_cachedText.mid(s, std::min(e - s, 512));
    // Keep Find single-line so block-local highlighter matches match counts.
    if (const qsizetype nl = selected.indexOf(QLatin1Char('\n')); nl >= 0)
        selected.truncate(nl);
    return selected;
}

QVariantMap Backend::replaceCurrent(const QString &replacement) {
    const int start = m_search.currentMatchStart();
    if (!m_document || start < 0)
        return m_search.currentMatchMap();
    const int len = static_cast<int>(m_search.query().size());
    if (!checkSizeDelta(start, len, replacement))
        return m_search.currentMatchMap();

    m_batchReplacing = true;
    QTextCursor cursor(m_document);
    cursor.beginEditBlock();
    cursor.setPosition(start);
    cursor.setPosition(start + len, QTextCursor::KeepAnchor);
    cursor.insertText(replacement);
    cursor.endEditBlock();
    m_batchReplacing = false;

    refreshSearchMatches(start + static_cast<int>(replacement.size()), false);
    return m_search.currentMatchMap();
}

int Backend::replaceAll(const QString &replacement) {
    if (!m_document || m_search.matchCount() == 0)
        return 0;
    const int qLen = static_cast<int>(m_search.query().size());
    const QList<int> matches = m_search.matches();
    const int count = static_cast<int>(matches.size());

    // Compute exact UTF-8 byte delta for the actual matched substrings (handling
    // case-insensitive matches whose byte length can differ from query's).
    qint64 removedBytes = 0;
    const QStringView cachedView(m_cachedText);
    for (const int pos : matches)
        removedBytes += utf8ByteLength(cachedView.sliced(pos, qLen));
    const qint64 addedBytes = static_cast<qint64>(count) * utf8ByteLength(replacement);
    if (m_utf8Bytes - removedBytes + addedBytes > DocumentStore::kMaxFileBytes) {
        setStatus(tr("This document exceeds Gonzo's 16 MB limit."), true);
        return 0;
    }

    m_batchReplacing = true;
    QTextCursor cursor(m_document);
    cursor.beginEditBlock();
    for (int i = matches.size() - 1; i >= 0; --i) {
        cursor.setPosition(matches.at(i));
        cursor.setPosition(matches.at(i) + qLen, QTextCursor::KeepAnchor);
        cursor.insertText(replacement);
    }
    cursor.endEditBlock();
    m_batchReplacing = false;

    refreshSearchMatches(0, false);
    return count;
}

void Backend::clearSearch() {
    const QList<int> prevMatches = m_search.matches();
    m_search.clear();
    if (m_highlighter)
        m_highlighter->clearSearchMatches(prevMatches);
    emit searchChanged();
}

void Backend::toggleSpellCheck() {
    if (!spellCheckAvailable()) {
        setStatus(tr("No Hunspell dictionary installed."));
        return;
    }
    m_spellCheckEnabled = !m_spellCheckEnabled;
    if (m_highlighter)
        m_highlighter->setSpellChecker(m_spellChecker.get(), spellCheckEnabled());
    scheduleSaveSettings();
    emit spellCheckChanged();
    setStatus(spellCheckEnabled() ? tr("Spell check on") : tr("Spell check off"));
}

QVariantMap Backend::spellingContextAt(int position) const {
    QVariantMap out{{QStringLiteral("misspelled"), false}};
    if (!spellCheckEnabled() || !m_document)
        return out;
    const QTextBlock block = m_document->findBlock(position);
    if (!block.isValid())
        return out;
    const int localPos = position - block.position();
    const QString text = block.text();
    for (const TextRange &r : m_spellChecker->misspelledRanges(text)) {
        if (localPos >= r.start && localPos <= r.end()) {
            const QString word = text.mid(r.start, r.length);
            out.insert(QStringLiteral("misspelled"), true);
            out.insert(QStringLiteral("word"), word);
            out.insert(QStringLiteral("start"), block.position() + r.start);
            out.insert(QStringLiteral("length"), r.length);
            out.insert(QStringLiteral("suggestions"), m_spellChecker->suggestions(word));
            return out;
        }
    }
    return out;
}

void Backend::replaceWordRange(int start, int length, const QString &replacement) {
    applyMutation(TextMutation{
        TextRange{start, length},
        replacement,
        TextRange{start + static_cast<int>(replacement.size()), 0}
    });
}

void Backend::ignoreWord(const QString &word) {
    if (!m_spellChecker || word.isEmpty())
        return;
    m_spellChecker->ignoreWord(word);
    if (m_highlighter)
        m_highlighter->rehighlight();
}

void Backend::clearRecentFiles() {
    m_store.clearRecentFiles();
    m_recentFiles.clear();
    emit recentFilesChanged();
}

bool Backend::tryRecoverDraft() {
    const auto draft = m_store.takeRecoverableDraft();
    if (!draft.has_value())
        return false;

    unwatchCurrentFile();
    ++m_ioGeneration;
    m_ioPool.waitForDone();
    m_filePath = draft->originalPath;
    m_usesCrlf = draft->text.contains(QStringLiteral("\r\n"));
    m_recordedBaseline = draft->recordedBaseline;
    m_hasConflictBaseline = draft->hasConflictBaseline;
    m_baselineSha256 = draft->conflictBaseline;
    m_conflictPending = false;
    // Never auto-save a recovered draft over its original until explicitly saved.
    m_autoSaveSuspended = true;
    if (!m_filePath.isEmpty())
        recordFileStat(m_filePath);

    loadTextIntoDocument(draft->text);
    setModified(true);
    setStatus(tr("Recovered draft — save to keep changes."));
    if (!m_filePath.isEmpty())
        watchCurrentFile();

    emit conflictChanged();
    emit documentChanged();
    return true;
}

void Backend::setLanguage(const QString &languageCode) {
    if (m_spellChecker) {
        m_spellChecker->setLanguage(languageCode);
        if (m_highlighter)
            m_highlighter->setSpellChecker(m_spellChecker.get(), spellCheckEnabled());
        emit spellCheckChanged();
    }
}

void Backend::retranslate() {
    if (!m_statusIsError && !m_conflictPending)
        setStatus(tr("Markdown"));
    emit documentChanged();
    emit pendingActionChanged();
}

void Backend::handleAutoSaveTimer() {
    m_autoSaveFirstDirty.invalidate();
    if (m_filePath.isEmpty() || !m_modified || m_autoSaveSuspended || m_conflictPending)
        return;

    // Snapshot implicitly-shared QString on the UI thread (O(1) refcount copy),
    // then encode UTF-8/CRLF, hash, and write atomically on the serial I/O worker.
    const QString targetPath = m_filePath;
    const QString textSnapshot = m_cachedText;
    const bool usesCrlf = m_usesCrlf;
    const QByteArray baseline = m_hasConflictBaseline ? m_baselineSha256 : QByteArray();
    const bool checkConflict = m_hasConflictBaseline;
    const uint64_t ioGen = ++m_ioGeneration;
    const uint64_t editRev = m_editRevision;
    const auto alive = m_alive;
    Backend *self = this;

    unwatchCurrentFile();
    m_ioPool.start([self, alive, targetPath, textSnapshot, usesCrlf, baseline, checkConflict, ioGen, editRev] {
        if (!alive->load())
            return;
        const QByteArray bytes = serializeUtf8(textSnapshot, usesCrlf);
        const WriteFileResult res = DocumentStore::writeFile(targetPath, bytes, baseline, checkConflict);
        if (!alive->load())
            return;
        QMetaObject::invokeMethod(self, [self, alive, res, ioGen, editRev] {
            if (!alive->load() || self->m_ioGeneration != ioGen)
                return;
            if (!res.ok) {
                if (!self->m_filePath.isEmpty())
                    self->watchCurrentFile();
                if (res.conflict) {
                    self->m_conflictPending = true;
                    self->m_autoSaveSuspended = true;
                    self->m_autoSaveTimer.stop();
                    emit self->conflictChanged();
                    self->setStatus(res.error, true);
                    emit self->externalChangeDetected(false, self->m_modified);
                } else {
                    self->setStatus(res.error, true);
                }
                return;
            }

            self->m_baselineSha256 = res.sha256;
            self->m_recordedBaseline = res.sha256;
            self->m_hasConflictBaseline = true;
            self->recordFileStat(self->m_filePath);
            self->watchCurrentFile();

            // Keep dirty state if further edits landed while the worker wrote.
            if (self->m_editRevision == editRev) {
                self->m_recoveryTimer.stop();
                self->m_recoveryFirstDirty.invalidate();
                self->m_ioPool.waitForDone();
                self->m_store.clearRecoveryDraft();
                self->setModified(false);
                self->setStatus(tr("Saved"));
            }
        }, Qt::QueuedConnection);
    });
}

void Backend::handleRecoveryTimer() {
    m_recoveryFirstDirty.invalidate();
    if (!m_modified)
        return;
    const QString basePath = m_store.prepareRecoveryBasePath();
    if (basePath.isEmpty())
        return;
    // Snapshot implicitly-shared QString on UI thread; encode & fsync off-thread.
    const QString originalPath = m_filePath;
    const QString textSnapshot = m_cachedText;
    const QByteArray baseline = !m_recordedBaseline.isEmpty() ? m_recordedBaseline : m_baselineSha256;
    const auto alive = m_alive;
    m_ioPool.start([alive, basePath, originalPath, textSnapshot, baseline] {
        if (!alive->load())
            return;
        DocumentStore::writeRecoveryFiles(basePath, originalPath, textSnapshot, baseline);
    });
}

void Backend::flushAutoSaveNow() {
    m_autoSaveTimer.stop();
    m_autoSaveFirstDirty.invalidate();
    if (m_filePath.isEmpty() || !m_modified || m_autoSaveSuspended || m_conflictPending)
        return;
    saveToPath(m_filePath, false);
}

void Backend::flushRecoveryNow() {
    m_recoveryTimer.stop();
    m_recoveryFirstDirty.invalidate();
    if (!m_modified)
        return;
    m_ioPool.waitForDone();
    m_store.writeRecoveryDraft(m_filePath, m_cachedText,
                               !m_recordedBaseline.isEmpty() ? m_recordedBaseline : m_baselineSha256);
}

void Backend::watchCurrentFile() {
    unwatchCurrentFile();
    if (m_filePath.isEmpty())
        return;
    const QFileInfo info(m_filePath);
    if (info.exists())
        m_fileWatcher.addPath(m_filePath);
    if (QFileInfo::exists(info.absolutePath()))
        m_fileWatcher.addPath(info.absolutePath());
}

void Backend::unwatchCurrentFile() {
    const QStringList paths = m_fileWatcher.files() + m_fileWatcher.directories();
    if (!paths.isEmpty())
        m_fileWatcher.removePaths(paths);
}

void Backend::handleWatchedFileChanged() {
    if (m_filePath.isEmpty() || !m_hasConflictBaseline)
        return;
    watchCurrentFile();

    // Fast pre-check so unrelated edits to sibling files in the same folder
    // never read or hash up to 16 MB on the UI thread.
    const QFileInfo info(m_filePath);
    if (info.exists() && m_knownFileSize >= 0 && m_knownFileMtimeMs >= 0
        && info.size() == m_knownFileSize
        && info.lastModified().toMSecsSinceEpoch() == m_knownFileMtimeMs) {
        return;
    }

    const QString path = m_filePath;
    const QByteArray baseline = m_baselineSha256;
    const uint64_t ioGen = m_ioGeneration;
    const auto alive = m_alive;
    Backend *self = this;

    m_ioPool.start([self, alive, path, baseline, ioGen] {
        if (!alive->load())
            return;
        bool deleted = false;
        const bool matches = DocumentStore::diskMatchesBaseline(path, baseline, &deleted);
        if (!alive->load() || matches)
            return;
        QMetaObject::invokeMethod(self, [self, alive, deleted, ioGen] {
            if (!alive->load() || self->m_ioGeneration != ioGen || self->m_conflictPending)
                return;
            self->m_conflictPending = true;
            self->m_autoSaveSuspended = true;
            self->m_autoSaveTimer.stop();
            self->m_autoSaveFirstDirty.invalidate();
            emit self->conflictChanged();
            self->setStatus(deleted
                                ? tr("The file was moved or deleted outside Gonzo.")
                                : tr("The file changed outside Gonzo."),
                            true);
            emit self->externalChangeDetected(deleted, self->m_modified);
        }, Qt::QueuedConnection);
    });
}

void Backend::handlePickerOpenSelected(const QUrl &url) {
    if (url.isLocalFile())
        openFileNow(url.toLocalFile());
}

void Backend::handlePickerSaveSelected(const QUrl &url) {
    if (url.isLocalFile())
        saveToPath(url.toLocalFile(), true);
}

void Backend::handlePickerCancelled(bool forSave) {
    if (forSave && m_resumePendingAfterSave) {
        m_resumePendingAfterSave = false;
        setPendingAction(PendingAction::None);
    }
}

void Backend::handlePickerFailed(const QString &message, bool forSave) {
    if (forSave && m_resumePendingAfterSave) {
        m_resumePendingAfterSave = false;
        setPendingAction(PendingAction::None);
    }
    setStatus(message, true);
}

void Backend::scheduleSaveSettings() {
    m_settings.scheduleSave(AppSettings{m_fontSize, m_spellCheckEnabled});
}
