#include "editor/CodeEditorPanel.hpp"

#include "common/ProjectUi.hpp"
#include "common/Theme.hpp"
#include "editor/ScriptApiCatalog.hpp"

#include <QAbstractItemView>
#include <QCompleter>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollBar>
#include <QSet>
#include <QSplitter>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>

namespace lumora::editor {

namespace {

QTextCharFormat textFormat(const QColor& color, bool bold = false, bool italic = false) {
    QTextCharFormat f;
    f.setForeground(color);
    if (bold) f.setFontWeight(QFont::Bold);
    f.setFontItalic(italic);
    return f;
}

constexpr int kMatchRole = Qt::UserRole + 1;   // the word the completer matches against
constexpr int kInsertRole = Qt::UserRole + 2;  // what goes into the file
constexpr int kReplaceDotRole = Qt::UserRole + 3;  // rewrite preceding '.' to ':' on insert

const QStringList& luaKeywords() {
    static const QStringList words = {
        "and", "as", "begin", "break", "case", "class", "continue", "default", "do", "else", "elseif", "end",
        "enum", "export", "extends", "false", "for", "function", "global", "goto", "if", "in", "instanceof",
        "local", "new", "nil", "not", "or", "parent", "repeat", "return", "switch", "then", "true", "type",
        "typeof", "until", "while"};
    return words;
}

bool isPlutoScript(const QString& path) {
    return path.endsWith(QLatin1String(".pluto"), Qt::CaseInsensitive) ||
           path.endsWith(QLatin1String(".lua"), Qt::CaseInsensitive);
}

bool isJsonLike(const QString& path) {
    const QString s = QFileInfo(path).suffix().toLower();
    return s == QLatin1String("json") || s == QLatin1String("lumora") || s == QLatin1String("lscene") ||
           s == QLatin1String("lprefab") || s == QLatin1String("lanim") || s == QLatin1String("lui");
}

class LineNumberArea final : public QWidget {
public:
    explicit LineNumberArea(CodeEdit* editor) : QWidget(editor), editor_(editor) {
        setCursor(Qt::PointingHandCursor);
        setToolTip(QObject::tr("Click a line number to toggle a Pluto breakpoint (F9)"));
    }
    [[nodiscard]] QSize sizeHint() const override { return {editor_->lineNumberAreaWidth(), 0}; }

protected:
    void paintEvent(QPaintEvent* event) override { editor_->paintLineNumbers(event); }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && isPlutoScript(editor_->path())) {
            const int line = editor_->lineAtY(static_cast<int>(event->position().y()));
            if (line > 0) editor_->toggleBreakpoint(line);
        }
    }

private:
    CodeEdit* editor_;
};

} // namespace

// ---- PlutoHighlighter --------------------------------------------------------------------------

PlutoHighlighter::PlutoHighlighter(QTextDocument* document, bool json) : QSyntaxHighlighter(document) {
    auto words = [](const QStringList& list) {
        return QRegularExpression(QStringLiteral("\\b(") + list.join(QLatin1Char('|')) + QStringLiteral(")\\b"));
    };
    comment_ = textFormat(QColor(0x7f, 0x84, 0x8e), false, true);
    if (json) {
        rules_.push_back({words({"true", "false", "null"}), textFormat(QColor(0xc6, 0x78, 0xdd), true)});
        rules_.push_back({QRegularExpression(QStringLiteral("-?\\b[0-9]+(\\.[0-9]+)?([eE][+-]?[0-9]+)?\\b")),
                          textFormat(QColor(0xd1, 0x9a, 0x66))});
        rules_.push_back({QRegularExpression(QStringLiteral("\"([^\"\\\\]|\\\\.)*\"(?=\\s*:)")),
                          textFormat(QColor(0x61, 0xaf, 0xef))});
        rules_.push_back({QRegularExpression(QStringLiteral(":\\s*\"([^\"\\\\]|\\\\.)*\"")),
                          textFormat(QColor(0x98, 0xc3, 0x79))});
        return;
    }
    const QStringList api = {"Pluto", "Behaviour", "vec3", "self", "extend", "start", "update", "onCollision", "onRpc",
                             "onPlayerJoined", "onPlayerLeft", "onConnected", "onDisconnected", "print",
                             "require", "math", "string", "table", "vector", "buffer", "bit32", "utf8",
                             "pairs", "ipairs", "tostring", "tonumber", "number", "boolean", "any"};
    rules_.push_back({words(luaKeywords()), textFormat(QColor(0xc6, 0x78, 0xdd), true)});
    rules_.push_back({words(api), textFormat(QColor(0xe5, 0xc0, 0x7b))});
    rules_.push_back({QRegularExpression(QStringLiteral("\\b[0-9]+(\\.[0-9]*)?\\b")), textFormat(QColor(0xd1, 0x9a, 0x66))});
    rules_.push_back({QRegularExpression(QStringLiteral("\\b[A-Za-z_][A-Za-z0-9_]*(?=\\s*\\()")), textFormat(QColor(0x61, 0xaf, 0xef))});
    rules_.push_back({QRegularExpression(QStringLiteral("\"([^\"\\\\]|\\\\.)*\"|'([^'\\\\]|\\\\.)*'|`([^`\\\\]|\\\\.)*`")), textFormat(QColor(0x98, 0xc3, 0x79))});
    rules_.push_back({QRegularExpression(QStringLiteral("--(?!\\[\\[)[^\n]*")), comment_});
    blockOpen_ = QStringLiteral("--[[");
    blockClose_ = QStringLiteral("]]");
}

void PlutoHighlighter::highlightBlock(const QString& text) {
    for (const Rule& rule : rules_) {
        for (auto it = rule.pattern.globalMatch(text); it.hasNext();) {
            const auto m = it.next();
            setFormat(static_cast<int>(m.capturedStart()), static_cast<int>(m.capturedLength()), rule.format);
        }
    }
    if (blockOpen_.isEmpty()) return;
    // Block comments may span lines: state 1 = inside one.
    setCurrentBlockState(0);
    qsizetype start = previousBlockState() == 1 ? 0 : text.indexOf(blockOpen_);
    while (start >= 0) {
        const qsizetype end =
            text.indexOf(blockClose_, start + (previousBlockState() == 1 && start == 0 ? 0 : blockOpen_.size()));
        qsizetype length;
        if (end < 0) {
            setCurrentBlockState(1);
            length = text.length() - start;
        } else {
            length = end - start + blockClose_.size();
        }
        setFormat(static_cast<int>(start), static_cast<int>(length), comment_);
        start = end < 0 ? -1 : text.indexOf(blockOpen_, start + length);
    }
}

// ---- CodeEdit --------------------------------------------------------------------------------

CodeEdit::CodeEdit(QString path, QWidget* parent) : QPlainTextEdit(parent), path_(std::move(path)) {
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    defaultFontPt_ = std::max(mono.pointSizeF(), 10.0);
    mono.setPointSizeF(defaultFontPt_);
    setFont(mono);
    setTabStopDistance(QFontMetricsF(mono).horizontalAdvance(QLatin1Char(' ')) * 4);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    viewport()->setMouseTracking(true);
    lineNumbers_ = new LineNumberArea(this);
    connect(this, &QPlainTextEdit::blockCountChanged, this, [this] { setViewportMargins(lineNumberAreaWidth(), 0, 0, 0); });
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& rect, int dy) {
        if (dy != 0) {
            lineNumbers_->scroll(0, dy);
        } else {
            lineNumbers_->update(0, rect.y(), lineNumbers_->width(), rect.height());
        }
    });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        highlightCurrentLine();
        if (!applyingRemote_) emitPresenceNow();
    });
    connect(this, &QPlainTextEdit::selectionChanged, this, [this] {
        if (!applyingRemote_) emitPresenceNow();
    });
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
    new PlutoHighlighter(document(), isJsonLike(path_));
    completions_ = new QStandardItemModel(this);
    completer_ = new QCompleter(completions_, this);
    completer_->setWidget(this);
    completer_->setCompletionMode(QCompleter::PopupCompletion);
    completer_->setCompletionRole(kMatchRole);
    completer_->setCaseSensitivity(Qt::CaseInsensitive);
    completer_->setFilterMode(Qt::MatchStartsWith);
    completer_->setMaxVisibleItems(12);
    connect(completer_, qOverload<const QModelIndex&>(&QCompleter::activated), this, &CodeEdit::insertCompletion);
    if (isPlutoScript(path_)) {
        breakpoints_ = pluto_debug::breakpoints(pluto_debug::keyOf(app::toPath(path_)));
    }
    load();
    highlightCurrentLine();
}

bool CodeEdit::load() {
    QFile file(path_);
    if (!file.open(QIODevice::ReadOnly)) return false;
    setPlainText(QString::fromUtf8(file.readAll()));
    document()->setModified(false);
    return true;
}

bool CodeEdit::save() {
    QSaveFile file(path_);  // atomic: hot reload never sees half a file
    if (!file.open(QIODevice::WriteOnly) || file.write(toPlainText().toUtf8()) < 0 || !file.commit()) return false;
    document()->setModified(false);
    emit saved(path_);
    return true;
}

void CodeEdit::goToLine(int line, int column) {
    QTextCursor cursor(document()->findBlockByNumber(std::max(line - 1, 0)));
    cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, std::max(column - 1, 0));
    setTextCursor(cursor);
    centerCursor();
    setFocus();
}

void CodeEdit::toggleBreakpoint(int line) {
    if (line <= 0) return;
    if (!breakpoints_.erase(line)) breakpoints_.insert(line);
    lineNumbers_->update();
    emit breakpointsChanged(path_, breakpoints_);
}

void CodeEdit::setBreakpoints(const std::set<int>& lines) {
    breakpoints_ = lines;
    lineNumbers_->update();
    emit breakpointsChanged(path_, breakpoints_);
}

void CodeEdit::setPausedLine(int line) {
    pausedLine_ = line;
    highlightCurrentLine();
    lineNumbers_->update();
}

int CodeEdit::lineAtY(int y) const {
    QTextBlock block = firstVisibleBlock();
    int number = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    while (block.isValid()) {
        if (block.isVisible() && y >= top && y < bottom) return number + 1;
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++number;
    }
    return 0;
}

int CodeEdit::lineNumberAreaWidth() const {
    int digits = 1;
    for (int max = std::max(1, blockCount()); max >= 10; max /= 10) ++digits;
    // Extra 14px on the left for breakpoint / execution arrow gutter markers.
    return 26 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * std::max(digits, 3);
}

void CodeEdit::paintLineNumbers(QPaintEvent* event) {
    QPainter painter(lineNumbers_);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(event->rect(), palette().color(QPalette::AlternateBase));
    QTextBlock block = firstVisibleBlock();
    int number = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    const int current = textCursor().blockNumber();
    const int lineH = fontMetrics().height();
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            const int lineNo = number + 1;
            const qreal cy = top + lineH * 0.5;
            if (breakpoints_.contains(lineNo)) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(228, 72, 72));
                painter.drawEllipse(QPointF(8.5, cy), 4.5, 4.5);
            }
            if (pausedLine_ == lineNo) {
                QPainterPath arrow;
                arrow.moveTo(4.5, cy - 4.5);
                arrow.lineTo(13.0, cy);
                arrow.lineTo(4.5, cy + 4.5);
                arrow.closeSubpath();
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(246, 200, 68));
                painter.drawPath(arrow);
            }
            bool lineHasError = false;
            bool lineHasWarning = false;
            for (const PlutoDiagnostic& d : diagnostics_) {
                if (lineNo >= d.line && lineNo <= d.endLine) {
                    if (d.isError) lineHasError = true;
                    else lineHasWarning = true;
                }
            }
            if ((lineHasError || lineHasWarning) && !breakpoints_.contains(lineNo) && pausedLine_ != lineNo) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(lineHasError ? QColor(232, 86, 86) : QColor(229, 192, 123));
                painter.drawEllipse(QPointF(8.5, cy), 3.0, 3.0);
            }
            painter.setPen(pausedLine_ == lineNo
                               ? QColor(246, 200, 68)
                               : (lineHasError ? QColor(238, 110, 110)
                                               : (number == current ? palette().color(QPalette::Text)
                                                                    : palette().color(QPalette::PlaceholderText))));
            painter.drawText(14, top, lineNumbers_->width() - 20, lineH, Qt::AlignRight, QString::number(lineNo));
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++number;
    }
}

void CodeEdit::resizeEvent(QResizeEvent* e) {
    QPlainTextEdit::resizeEvent(e);
    const QRect r = contentsRect();
    lineNumbers_->setGeometry(QRect(r.left(), r.top(), lineNumberAreaWidth(), r.height()));
}

void CodeEdit::setDiagnostics(std::vector<PlutoDiagnostic> diagnostics) {
    diagnostics_ = std::move(diagnostics);
    highlightCurrentLine();
}

QTextCursor CodeEdit::cursorAtLineCol(int line, int col) const {
    const int maxBlock = std::max(0, blockCount() - 1);
    QTextBlock block = document()->findBlockByNumber(std::clamp(line - 1, 0, maxBlock));
    if (!block.isValid()) block = document()->firstBlock();
    const int maxOffset = std::max(0, block.length() - 1);
    QTextCursor c(block);
    c.setPosition(block.position() + std::clamp(col - 1, 0, maxOffset));
    return c;
}

void CodeEdit::setRemoteCursors(std::vector<RemoteCodeCursor> cursors) {
    remoteCursors_ = std::move(cursors);
    highlightCurrentLine();
    viewport()->update();
}

void CodeEdit::applyRemoteContent(const QString& content, bool saved) {
    const QString currentText = toPlainText();
    if (currentText == content) {
        if (saved && document()->isModified()) {
            QSaveFile file(path_);
            if (file.open(QIODevice::WriteOnly) && file.write(content.toUtf8()) >= 0 && file.commit()) {
                document()->setModified(false);
            }
        }
        return;
    }

    const int savedVScroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    const int savedHScroll = horizontalScrollBar() ? horizontalScrollBar()->value() : 0;

    // Minimal common-prefix / common-suffix span replacement so local cursor & scroll stay steady.
    qsizetype prefix = 0;
    const qsizetype minLen = std::min(currentText.size(), content.size());
    while (prefix < minLen && currentText.at(prefix) == content.at(prefix)) ++prefix;
    qsizetype suffix = 0;
    while (suffix < (minLen - prefix) &&
           currentText.at(currentText.size() - 1 - suffix) == content.at(content.size() - 1 - suffix)) {
        ++suffix;
    }

    applyingRemote_ = true;
    {
        QTextCursor editCursor(document());
        editCursor.beginEditBlock();
        editCursor.setPosition(static_cast<int>(prefix));
        editCursor.setPosition(static_cast<int>(currentText.size() - suffix), QTextCursor::KeepAnchor);
        editCursor.insertText(content.mid(prefix, content.size() - prefix - suffix));
        editCursor.endEditBlock();
    }
    if (saved) {
        QSaveFile file(path_);
        if (file.open(QIODevice::WriteOnly) && file.write(content.toUtf8()) >= 0 && file.commit()) {
            document()->setModified(false);
        }
    }
    applyingRemote_ = false;

    if (verticalScrollBar()) verticalScrollBar()->setValue(savedVScroll);
    if (horizontalScrollBar()) horizontalScrollBar()->setValue(savedHScroll);
    viewport()->update();
}

void CodeEdit::emitPresenceNow() {
    const QTextCursor c = textCursor();
    const int line = c.blockNumber() + 1;
    const int col = c.positionInBlock() + 1;
    QTextCursor anchor = c;
    anchor.setPosition(c.anchor());
    const int anchorLine = anchor.blockNumber() + 1;
    const int anchorCol = anchor.positionInBlock() + 1;
    emit localPresenceChanged(line, col, anchorLine, anchorCol, hasLocalMouse_, localMouseLine_, localMouseCol_);
}

void CodeEdit::jumpToNextDiagnostic() {
    if (diagnostics_.empty()) return;
    const int curLine = textCursor().blockNumber() + 1;
    const int curCol = textCursor().positionInBlock() + 1;
    const PlutoDiagnostic* target = &diagnostics_.front();
    for (const PlutoDiagnostic& d : diagnostics_) {
        if (d.line > curLine || (d.line == curLine && d.column > curCol)) {
            target = &d;
            break;
        }
    }
    goToLine(target->line, target->column);
}

void CodeEdit::highlightCurrentLine() {
    QList<QTextEdit::ExtraSelection> selections;
    QTextEdit::ExtraSelection line;
    QColor color = palette().color(QPalette::Highlight);
    color.setAlpha(28);
    line.format.setBackground(color);
    line.format.setProperty(QTextFormat::FullWidthSelection, true);
    line.cursor = textCursor();
    line.cursor.clearSelection();
    selections.append(line);
    if (pausedLine_ > 0) {
        QTextBlock block = document()->findBlockByNumber(pausedLine_ - 1);
        if (block.isValid()) {
            QTextEdit::ExtraSelection paused;
            paused.format.setBackground(QColor(240, 190, 40, 64));
            paused.format.setProperty(QTextFormat::FullWidthSelection, true);
            paused.cursor = QTextCursor(block);
            selections.append(paused);
        }
    }
    for (const RemoteCodeCursor& rc : remoteCursors_) {
        if (rc.anchorLine == rc.line && rc.anchorCol == rc.col) continue;
        QTextCursor sel = cursorAtLineCol(rc.anchorLine, rc.anchorCol);
        const QTextCursor end = cursorAtLineCol(rc.line, rc.col);
        sel.setPosition(end.position(), QTextCursor::KeepAnchor);
        QTextEdit::ExtraSelection remoteSel;
        QColor fill = rc.color.isValid() ? rc.color : QColor(0x4f, 0x8c, 0xff);
        fill.setAlpha(60);
        remoteSel.format.setBackground(fill);
        remoteSel.cursor = sel;
        selections.append(remoteSel);
    }
    for (const PlutoDiagnostic& d : diagnostics_) {
        QTextBlock startBlock = document()->findBlockByNumber(std::max(0, d.line - 1));
        QTextBlock endBlock = document()->findBlockByNumber(std::max(0, d.endLine - 1));
        if (!startBlock.isValid()) continue;
        if (!endBlock.isValid()) endBlock = startBlock;
        const int startPos = startBlock.position() +
                             std::clamp(d.column - 1, 0, std::max(0, startBlock.length() - 1));
        int endPos = endBlock.position() +
                     std::clamp(d.endColumn - 1, 0, std::max(0, endBlock.length() - 1));
        if (endPos <= startPos) {
            endPos = std::min(startBlock.position() + std::max(0, startBlock.length() - 1), startPos + 1);
        }
        if (endPos <= startPos && startBlock.length() > 1) {
            QTextCursor c(startBlock);
            c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            QTextEdit::ExtraSelection sq;
            sq.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
            sq.format.setUnderlineColor(d.isError ? QColor(235, 87, 87) : QColor(229, 192, 123));
            sq.cursor = c;
            selections.append(sq);
            continue;
        }
        QTextCursor c(document());
        c.setPosition(startPos);
        c.setPosition(endPos, QTextCursor::KeepAnchor);
        QTextEdit::ExtraSelection sq;
        sq.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
        sq.format.setUnderlineColor(d.isError ? QColor(235, 87, 87) : QColor(229, 192, 123));
        sq.cursor = c;
        selections.append(sq);
    }
    // Matching bracket highlight: (), {}, []
    if (!textCursor().hasSelection()) {
        const QString docText = toPlainText();
        const int pos = textCursor().position();
        auto checkBracket = [&](int idx) -> int {
            if (idx < 0 || idx >= docText.size()) return -1;
            const QChar ch = docText.at(idx);
            QChar openCh, closeCh;
            int step = 0;
            if (ch == QLatin1Char('(')) { openCh = ch; closeCh = QLatin1Char(')'); step = 1; }
            else if (ch == QLatin1Char('[')) { openCh = ch; closeCh = QLatin1Char(']'); step = 1; }
            else if (ch == QLatin1Char('{')) { openCh = ch; closeCh = QLatin1Char('}'); step = 1; }
            else if (ch == QLatin1Char(')')) { openCh = QLatin1Char('('); closeCh = ch; step = -1; }
            else if (ch == QLatin1Char(']')) { openCh = QLatin1Char('['); closeCh = ch; step = -1; }
            else if (ch == QLatin1Char('}')) { openCh = QLatin1Char('{'); closeCh = ch; step = -1; }
            else return -1;
            int depth = 0;
            const int limit = std::min<int>(static_cast<int>(docText.size()), 16384);
            for (int i = idx; i >= 0 && i < limit; i += step) {
                const QChar cur = docText.at(i);
                if (cur == openCh) depth += (step > 0 ? 1 : -1);
                else if (cur == closeCh) depth += (step > 0 ? -1 : 1);
                if (depth == 0) return i;
            }
            return -1;
        };
        int b1 = pos > 0 ? pos - 1 : -1;
        int b2 = checkBracket(b1);
        if (b2 < 0) {
            b1 = pos;
            b2 = checkBracket(b1);
        }
        if (b2 >= 0) {
            for (int p : {b1, b2}) {
                QTextCursor bc(document());
                bc.setPosition(p);
                bc.setPosition(p + 1, QTextCursor::KeepAnchor);
                QTextEdit::ExtraSelection bs;
                bs.format.setBackground(QColor(80, 175, 220, 70));
                bs.format.setForeground(QColor(230, 248, 255));
                bs.cursor = bc;
                selections.append(bs);
            }
        }

        // Subtle occurrence highlights for the identifier under cursor
        QTextCursor wordCur = textCursor();
        wordCur.select(QTextCursor::WordUnderCursor);
        const QString word = wordCur.selectedText();
        static const QRegularExpression identRe(QStringLiteral("^[A-Za-z_]\\w+$"));
        if (word.size() >= 2 && identRe.match(word).hasMatch()) {
            const QRegularExpression occRe(QStringLiteral("\\b") + QRegularExpression::escape(word) + QStringLiteral("\\b"));
            int count = 0;
            for (auto it = occRe.globalMatch(docText); it.hasNext() && count < 64;) {
                const auto m = it.next();
                if (m.capturedStart() == wordCur.selectionStart()) continue;
                QTextCursor oc(document());
                oc.setPosition(static_cast<int>(m.capturedStart()));
                oc.setPosition(static_cast<int>(m.capturedEnd()), QTextCursor::KeepAnchor);
                QTextEdit::ExtraSelection os;
                os.format.setBackground(QColor(130, 170, 255, 38));
                os.cursor = oc;
                selections.append(os);
                ++count;
            }
        }
    }
    setExtraSelections(selections);
    lineNumbers_->update();
}

bool CodeEdit::event(QEvent* e) {
    // Ctrl+S saves this file even though the editor window has a Save Scene shortcut.
    if (e->type() == QEvent::ShortcutOverride) {
        auto* key = static_cast<QKeyEvent*>(e);
        if (key->matches(QKeySequence::Save)) {
            e->accept();
            return true;
        }
    }
    return QPlainTextEdit::event(e);
}

bool CodeEdit::viewportEvent(QEvent* e) {
    if (e->type() == QEvent::MouseMove) {
        auto* me = static_cast<QMouseEvent*>(e);
        const QTextCursor tc = cursorForPosition(me->position().toPoint());
        const int line = tc.blockNumber() + 1;
        const int col = tc.positionInBlock() + 1;
        if (!hasLocalMouse_ || line != localMouseLine_ || col != localMouseCol_) {
            hasLocalMouse_ = true;
            localMouseLine_ = line;
            localMouseCol_ = col;
            if (!applyingRemote_) emitPresenceNow();
        }
    } else if (e->type() == QEvent::Leave) {
        if (hasLocalMouse_) {
            hasLocalMouse_ = false;
            if (!applyingRemote_) emitPresenceNow();
        }
    } else if (e->type() == QEvent::ToolTip && isPlutoScript(path_)) {
        auto* help = static_cast<QHelpEvent*>(e);
        const QTextCursor tc = cursorForPosition(help->pos());
        const int lineNo = tc.blockNumber() + 1;
        const int colNo = tc.positionInBlock() + 1;
        QStringList tips;
        for (const PlutoDiagnostic& d : diagnostics_) {
            const bool inside = (lineNo > d.line || (lineNo == d.line && colNo >= d.column)) &&
                                (lineNo < d.endLine || (lineNo == d.endLine && colNo <= std::max(d.endColumn, d.column + 1)));
            if (inside) {
                tips << QStringLiteral("[%1] %2")
                            .arg(QString::fromStdString(d.code), QString::fromStdString(d.message));
            }
        }
        if (tips.isEmpty() && analyzer_ != nullptr) {
            if (auto ty = analyzer_->hoverType(path_.toStdString(), toPlainText().toStdString(), lineNo, colNo)) {
                tips << QStringLiteral("Pluto: %1").arg(QString::fromStdString(*ty));
            }
        }
        if (!tips.isEmpty()) {
            QToolTip::showText(help->globalPos(), tips.join(QLatin1Char('\n')), this);
            return true;
        }
        QToolTip::hideText();
    } else if (e->type() == QEvent::Wheel) {
        auto* we = static_cast<QWheelEvent*>(e);
        if ((we->modifiers() & Qt::ControlModifier) != 0) {
            const int dy = we->angleDelta().y();
            if (dy != 0) adjustFontSize(dy > 0 ? 1.0 : -1.0);
            we->accept();
            return true;
        }
    }
    return QPlainTextEdit::viewportEvent(e);
}

void CodeEdit::paintEvent(QPaintEvent* e) {
    QPlainTextEdit::paintEvent(e);
    if (remoteCursors_.empty()) return;

    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, true);
    QFont tagFont = font();
    tagFont.setPointSizeF(std::max(7.5, tagFont.pointSizeF() - 2.0));
    tagFont.setBold(true);
    painter.setFont(tagFont);
    const QFontMetrics fm(tagFont);
    const QRect vp = viewport()->rect();

    for (const RemoteCodeCursor& rc : remoteCursors_) {
        const QColor col = rc.color.isValid() ? rc.color : QColor(0x4f, 0x8c, 0xff);
        const QColor textCol = col.lightnessF() > 0.62 ? QColor(0x10, 0x12, 0x16) : QColor(Qt::white);

        // 1. Live remote typing caret + floating name pill
        const QRect caret = cursorRect(cursorAtLineCol(rc.line, rc.col));
        if (caret.bottom() >= vp.top() - 24 && caret.top() <= vp.bottom() + 24) {
            painter.fillRect(QRect(caret.left(), caret.top(), 2, std::max(caret.height(), 12)), col);

            const QString label = rc.typing ? (rc.name + QStringLiteral(" ✎")) : rc.name;
            const int pillW = fm.horizontalAdvance(label) + 10;
            const int pillH = fm.height() + 3;
            const int pillX = std::clamp(caret.left(), 2, std::max(2, vp.width() - pillW - 2));
            int pillY = caret.top() - pillH - 1;
            if (pillY < 2) pillY = caret.bottom() + 2;
            const QRectF pillRect(pillX, pillY, pillW, pillH);
            painter.setPen(Qt::NoPen);
            painter.setBrush(col);
            painter.drawRoundedRect(pillRect, 3.5, 3.5);
            painter.setPen(textCol);
            painter.drawText(pillRect, Qt::AlignCenter, label);
        }

        // 2. Live remote mouse pointer arrow + subtle name tag
        if (rc.hasMouse) {
            const QRect mr = cursorRect(cursorAtLineCol(rc.mouseLine, rc.mouseCol));
            const QPointF tip(mr.left() + 1.0, mr.center().y());
            if (vp.adjusted(-20, -20, 20, 20).contains(tip.toPoint())) {
                QPainterPath arrow;
                arrow.moveTo(tip);
                arrow.lineTo(tip + QPointF(0.0, 14.0));
                arrow.lineTo(tip + QPointF(4.0, 10.5));
                arrow.lineTo(tip + QPointF(10.0, 10.5));
                arrow.closeSubpath();
                painter.setPen(QPen(QColor(0x10, 0x12, 0x16), 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.setBrush(col);
                painter.drawPath(arrow);

                const int mw = fm.horizontalAdvance(rc.name) + 8;
                const int mh = fm.height() + 2;
                const QRectF mTag(std::clamp(static_cast<int>(tip.x()) + 11, 2, std::max(2, vp.width() - mw - 2)),
                                  std::clamp(static_cast<int>(tip.y()) + 10, 2, std::max(2, vp.height() - mh - 2)),
                                  mw, mh);
                QColor tagBg = col;
                tagBg.setAlpha(215);
                painter.setPen(Qt::NoPen);
                painter.setBrush(tagBg);
                painter.drawRoundedRect(mTag, 3.0, 3.0);
                painter.setPen(textCol);
                painter.drawText(mTag, Qt::AlignCenter, rc.name);
            }
        }
    }
}

void CodeEdit::setDynamicProviders(StringListProvider tagsProvider, StringListProvider uiWidgetsProvider,
                                   StringListProvider layersProvider) {
    tagsProvider_ = std::move(tagsProvider);
    uiWidgetsProvider_ = std::move(uiWidgetsProvider);
    layersProvider_ = std::move(layersProvider);
}

void CodeEdit::showCallTip() {
    if (!isPlutoScript(path_)) return;
    const QTextCursor cursor = textCursor();
    const QString before = cursor.block().text().left(cursor.positionInBlock());
    int depth = 0;
    int openPos = -1;
    bool inSingle = false;
    bool inDouble = false;
    for (int i = static_cast<int>(before.size()) - 1; i >= 0; --i) {
        const QChar c = before.at(i);
        if (c == QLatin1Char('"') && !inSingle) inDouble = !inDouble;
        else if (c == QLatin1Char('\'') && !inDouble) inSingle = !inSingle;
        if (inSingle || inDouble) continue;
        if (c == QLatin1Char(')')) {
            ++depth;
        } else if (c == QLatin1Char('(')) {
            if (depth == 0) {
                openPos = i;
                break;
            }
            --depth;
        }
    }
    if (openPos <= 0) {
        QToolTip::hideText();
        return;
    }
    static const QRegularExpression fnExpr(QStringLiteral("(?:[A-Za-z_]\\w*\\s*[:.]\\s*)?([A-Za-z_]\\w*)\\s*$"));
    const auto m = fnExpr.match(before.left(openPos));
    if (!m.hasMatch()) {
        QToolTip::hideText();
        return;
    }
    const QString fnName = m.captured(1);
    for (const ScriptApiEntry& entry : scriptApi()) {
        if (fnName == QLatin1String(entry.name) && QString::fromUtf8(entry.signature).contains(QLatin1Char('('))) {
            const QString sig = QString::fromUtf8(entry.signature);
            const QString doc = QString::fromUtf8(entry.doc);
            const QString tip = doc.isEmpty() ? sig : (sig + QStringLiteral("\n") + doc);
            const QPoint pt = viewport()->mapToGlobal(cursorRect().topLeft() - QPoint(0, 28));
            QToolTip::showText(pt, tip, this);
            return;
        }
    }
}

void CodeEdit::showCompletions(bool forced) {
    using Scope = ScriptApiEntry::Scope;
    const QTextCursor cursor = textCursor();
    const QString before = cursor.block().text().left(cursor.positionInBlock());
    const qsizetype comment = before.indexOf(QStringLiteral("--"));
    const bool inComment = comment >= 0 && before.left(comment).count(QLatin1Char('"')) % 2 == 0 &&
                           before.left(comment).count(QLatin1Char('\'')) % 2 == 0;
    if (inComment) {
        completer_->popup()->hide();
        return;
    }

    static const QRegularExpression keyCall(QStringLiteral("\\b(?:keyDown|keyPressed)\\s*\\(\\s*[\"'](\\w*)$"));
    static const QRegularExpression mouseCall(QStringLiteral("\\b(?:mouseDown|mousePressed|mouseReleased)\\s*\\(\\s*[\"'](\\w*)$"));
    static const QRegularExpression tagCall(
        QStringLiteral("\\b(?:findWithTag|findAllWithTag|findByTag|findAllByTag|compareTag|setTag)\\s*\\(\\s*(?:[^,]*,\\s*)?[\"']([A-Za-z0-9_\\- ]*)$"));
    static const QRegularExpression layerCall(
        QStringLiteral("\\b(?:setLayer|layerMask|layersCollide|setLayersCollide)\\s*\\([^)]*[\"']([A-Za-z0-9_\\- ]*)$"));
    static const QRegularExpression busCall(
        QStringLiteral("\\b(?:setBusVolume|busVolume|setBusMuted|busMuted)\\s*\\(\\s*[\"'](\\w*)$"));
    static const QRegularExpression uiWidgetCall(
        QStringLiteral("\\b(?:uiClicked|uiChanged|uiValue|setUiValue|setUiText|setUiVisible|uiText)\\s*\\(\\s*[\"']([A-Za-z0-9_\\- .]*)$"));
    static const QRegularExpression PlutoMember(QStringLiteral("\\bPluto\\.(\\w*)$"));
    static const QRegularExpression method(QStringLiteral("(?:\\b[A-Za-z_]\\w*|\\)|\\]):(\\w*)$"));
    static const QRegularExpression member(QStringLiteral("(?:\\b[A-Za-z_]\\w*|\\)|\\])\\.(\\w*)$"));
    static const QRegularExpression plain(QStringLiteral("\\b([A-Za-z_]\\w*)$"));

    QString prefix;
    std::vector<Scope> scopes;
    bool documentWords = false;
    bool insideString = false;
    bool dynamicTags = false;
    bool dynamicUiWidgets = false;
    bool dynamicLayers = false;

    if (const auto m = keyCall.match(before); m.hasMatch()) {
        prefix = m.captured(1);
        scopes = {Scope::Key};
        insideString = true;
    } else if (const auto m2 = mouseCall.match(before); m2.hasMatch()) {
        prefix = m2.captured(1);
        scopes = {Scope::MouseButton};
        insideString = true;
    } else if (const auto mTag = tagCall.match(before); mTag.hasMatch()) {
        prefix = mTag.captured(1);
        scopes = {Scope::Tag};
        insideString = true;
        dynamicTags = true;
    } else if (const auto mLayer = layerCall.match(before); mLayer.hasMatch()) {
        prefix = mLayer.captured(1);
        scopes = {Scope::PhysicsLayer};
        insideString = true;
        dynamicLayers = true;
    } else if (const auto mBus = busCall.match(before); mBus.hasMatch()) {
        prefix = mBus.captured(1);
        scopes = {Scope::AudioBus};
        insideString = true;
    } else if (const auto mUi = uiWidgetCall.match(before); mUi.hasMatch()) {
        prefix = mUi.captured(1);
        insideString = true;
        dynamicUiWidgets = true;
    } else {
        if (before.count(QLatin1Char('"')) % 2 == 1 || before.count(QLatin1Char('\'')) % 2 == 1) {
            completer_->popup()->hide();
            return;
        }
        if (const auto mLum = PlutoMember.match(before); mLum.hasMatch()) {
            prefix = mLum.captured(1);
            scopes = {Scope::PlutoMember};
        } else if (const auto m3 = method.match(before); m3.hasMatch()) {
            prefix = m3.captured(1);
            scopes = {Scope::Behaviour, Scope::Member};
        } else if (const auto m4 = member.match(before); m4.hasMatch() && !before.endsWith(QStringLiteral(".."))) {
            prefix = m4.captured(1);
            scopes = {Scope::Member};
        } else if (const auto m5 = plain.match(before); m5.hasMatch() || forced) {
            prefix = m5.hasMatch() ? m5.captured(1) : QString();
            if (!forced && prefix.size() < 2) {
                completer_->popup()->hide();
                return;
            }
            scopes = {Scope::Behaviour, Scope::Global};
            documentWords = true;
        } else {
            completer_->popup()->hide();
            return;
        }
    }

    completions_->clear();
    QSet<QString> seen;
    auto add = [&](const QString& match, const QString& display, const QString& insert, const QString& doc,
                   bool replaceDot = false) {
        if (seen.contains(match)) return;
        seen.insert(match);
        auto* item = new QStandardItem(doc.isEmpty() ? display : display + QStringLiteral("    — ") + doc);
        item->setData(match, kMatchRole);
        item->setData(insert, kInsertRole);
        item->setData(replaceDot, kReplaceDotRole);
        item->setToolTip(doc);
        completions_->appendRow(item);
    };
    if (dynamicTags && tagsProvider_) {
        for (const QString& tag : tagsProvider_()) {
            if (!tag.isEmpty()) add(tag, QStringLiteral("\"%1\"").arg(tag), tag, tr("Scene tag"));
        }
    }
    if (dynamicUiWidgets && uiWidgetsProvider_) {
        for (const QString& w : uiWidgetsProvider_()) {
            if (!w.isEmpty()) add(w, QStringLiteral("\"%1\"").arg(w), w, tr("UI widget"));
        }
    }
    if (dynamicLayers && layersProvider_) {
        for (const QString& l : layersProvider_()) {
            if (!l.isEmpty()) add(l, QStringLiteral("\"%1\"").arg(l), l, tr("Physics layer"));
        }
    }
    // Type-aware completions from Pluto.Analysis first (real inferred fields, locals, modules & types).
    if (!insideString && analyzer_ != nullptr && isPlutoScript(path_)) {
        const int lineNo = cursor.blockNumber() + 1;
        const int colNo = cursor.positionInBlock() + 1;
        const auto inferred = analyzer_->complete(path_.toStdString(), toPlainText().toStdString(), lineNo, colNo);
        for (const PlutoCompletion& c : inferred) {
            const QString name = QString::fromStdString(c.label);
            QString insert = name;
            if (c.addParens) insert += QStringLiteral("()");
            QString display = name;
            if (!c.typeText.empty()) {
                display += QStringLiteral(": ") + QString::fromStdString(c.typeText);
            }
            const QString doc = QString::fromStdString(c.kind);
            add(name, display, insert, doc, c.replaceDotWithColon);
        }
    }
    for (const ScriptApiEntry& entry : scriptApi()) {
        if (std::find(scopes.begin(), scopes.end(), entry.scope) == scopes.end()) continue;
        const QString name = QString::fromLatin1(entry.name);
        const QString signature = QString::fromUtf8(entry.signature);
        QString insert = name;
        if (!insideString) {
            const bool function =
                (entry.scope == Scope::Behaviour && !signature.startsWith(QStringLiteral("function "))) ||
                (entry.scope == Scope::Member && signature.endsWith(QLatin1Char(')'))) ||
                (entry.scope == Scope::Global && signature.endsWith(QLatin1Char(')'))) ||
                (entry.scope == Scope::PlutoMember && signature.endsWith(QLatin1Char(')')) && name == QLatin1String("extend"));
            if (function) insert += QStringLiteral("()");
        }
        add(name, signature, insert, QString::fromUtf8(entry.doc));
    }
    if (documentWords) {
        for (const QString& word : luaKeywords()) add(word, word, word, {});
        static const QRegularExpression identifier(QStringLiteral("\\b[A-Za-z_]\\w{2,}\\b"));
        const QString text = toPlainText();
        for (auto it = identifier.globalMatch(text); it.hasNext();) {
            const QString word = it.next().captured();
            if (word != prefix) add(word, word, word, {});
        }
    }
    completions_->sort(0);
    completionStart_ = cursor.position() - static_cast<int>(prefix.size());
    completer_->setCompletionPrefix(prefix);
    if (completer_->completionCount() == 0 ||
        (completer_->completionCount() == 1 && completer_->currentCompletion() == prefix && !forced)) {
        completer_->popup()->hide();
        return;
    }
    completer_->popup()->setCurrentIndex(completer_->completionModel()->index(0, 0));
    QRect rect = cursorRect();
    rect.setWidth(std::min(560, completer_->popup()->sizeHintForColumn(0) +
                                    completer_->popup()->verticalScrollBar()->sizeHint().width() + 8));
    completer_->complete(rect);
}

void CodeEdit::insertCompletion(const QModelIndex& index) {
    const QString insert = index.data(kInsertRole).toString();
    if (insert.isEmpty()) return;
    const bool replaceDot = index.data(kReplaceDotRole).toBool();
    QTextCursor cursor = textCursor();
    int start = completionStart_;
    if (replaceDot && start > 0 && document()->characterAt(start - 1) == QLatin1Char('.')) {
        --start;
        cursor.setPosition(start, QTextCursor::KeepAnchor);
        cursor.insertText(QLatin1Char(':') + insert);
    } else {
        cursor.setPosition(start, QTextCursor::KeepAnchor);
        cursor.insertText(insert);
    }
    const QString signature = index.data(Qt::DisplayRole).toString();
    const bool insideParens = insert.endsWith(QStringLiteral("()")) && !signature.contains(QStringLiteral("()"));
    if (insideParens) {
        cursor.movePosition(QTextCursor::Left);
    }
    setTextCursor(cursor);
    if (insideParens) showCallTip();
}

void CodeEdit::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Tab && e->modifiers() == Qt::NoModifier && isPlutoScript(path_) && !textCursor().hasSelection()) {
        QTextCursor c = textCursor();
        const QString before = c.block().text().left(c.positionInBlock());
        static const QRegularExpression wordTail(QStringLiteral("(?:^|\\s)([A-Za-z_]\\w*)$"));
        if (const auto m = wordTail.match(before); m.hasMatch()) {
            const QString key = m.captured(1);
            QString indent;
            for (QChar ch : c.block().text()) {
                if (ch != QLatin1Char(' ') && ch != QLatin1Char('\t')) break;
                indent += ch;
            }
            struct Snippet { const char* trigger; QString body; int cursorBack; };
            const std::vector<Snippet> snippets = {
                {"upd", QStringLiteral("function update(dt)\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 4},
                {"str", QStringLiteral("function start()\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 4},
                {"col", QStringLiteral("function onCollision(other)\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 4},
                {"fori", QStringLiteral("for i = 1, 10 do\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 4},
                {"forp", QStringLiteral("for k, v in pairs(t) do\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 4},
                {"iff", QStringLiteral("if  then\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 14},
                {"exp", QStringLiteral("--@export name number = 1"), 0},
            };
            for (const Snippet& sn : snippets) {
                if (key == QLatin1String(sn.trigger)) {
                    completer_->popup()->hide();
                    c.beginEditBlock();
                    c.setPosition(c.position() - static_cast<int>(key.size()), QTextCursor::KeepAnchor);
                    c.insertText(sn.body);
                    if (sn.cursorBack > 0) c.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, sn.cursorBack);
                    c.endEditBlock();
                    setTextCursor(c);
                    return;
                }
            }
        }
    }
    if (completer_->popup()->isVisible()) {
        switch (e->key()) {
            case Qt::Key_Enter:
            case Qt::Key_Return:
            case Qt::Key_Tab:
            case Qt::Key_Backtab:
            case Qt::Key_Escape:
                e->ignore();
                return;
            default:
                break;
        }
    }
    if (e->key() == Qt::Key_F9 && isPlutoScript(path_)) {
        toggleBreakpoint(textCursor().blockNumber() + 1);
        return;
    }
    if (e->key() == Qt::Key_F8 && isPlutoScript(path_)) {
        jumpToNextDiagnostic();
        return;
    }
    if (e->key() == Qt::Key_Space && (e->modifiers() & Qt::ControlModifier)) {
        showCompletions(true);
        return;
    }
    // Ctrl+/ : toggle Lua line comment (`-- `) on current line or selected lines
    if (e->key() == Qt::Key_Slash && (e->modifiers() & Qt::ControlModifier) && !(e->modifiers() & Qt::AltModifier)) {
        QTextCursor c = textCursor();
        const int startPos = std::min(c.anchor(), c.position());
        const int endPos = std::max(c.anchor(), c.position());
        QTextBlock firstBlock = document()->findBlock(startPos);
        QTextBlock lastBlock = document()->findBlock(endPos > startPos && document()->findBlock(endPos).position() == endPos
                                                         ? endPos - 1
                                                         : endPos);
        bool allCommented = true;
        for (QTextBlock b = firstBlock; b.isValid(); b = b.next()) {
            const QString t = b.text().trimmed();
            if (!t.isEmpty() && !t.startsWith(QStringLiteral("--"))) {
                allCommented = false;
                break;
            }
            if (b == lastBlock) break;
        }
        c.beginEditBlock();
        for (QTextBlock b = firstBlock; b.isValid(); b = b.next()) {
            const QString line = b.text();
            if (allCommented) {
                const qsizetype idx = line.indexOf(QStringLiteral("--"));
                if (idx >= 0) {
                    const int removeLen = (idx + 2 < line.size() && line.at(idx + 2) == QLatin1Char(' ')) ? 3 : 2;
                    QTextCursor lc(b);
                    lc.setPosition(b.position() + static_cast<int>(idx));
                    lc.setPosition(b.position() + static_cast<int>(idx) + removeLen, QTextCursor::KeepAnchor);
                    lc.removeSelectedText();
                }
            } else if (!line.trimmed().isEmpty() || firstBlock == lastBlock) {
                int indent = 0;
                while (indent < line.size() && (line.at(indent) == QLatin1Char(' ') || line.at(indent) == QLatin1Char('\t'))) {
                    ++indent;
                }
                QTextCursor lc(b);
                lc.setPosition(b.position() + indent);
                lc.insertText(QStringLiteral("-- "));
            }
            if (b == lastBlock) break;
        }
        c.endEditBlock();
        return;
    }
    // Ctrl+D : duplicate current line (or selected block range)
    if (e->key() == Qt::Key_D && (e->modifiers() & Qt::ControlModifier) && !(e->modifiers() & Qt::AltModifier)) {
        QTextCursor c = textCursor();
        const int startPos = std::min(c.anchor(), c.position());
        const int endPos = std::max(c.anchor(), c.position());
        const QTextBlock firstBlock = document()->findBlock(startPos);
        const QTextBlock lastBlock = document()->findBlock(endPos);
        QStringList lines;
        for (QTextBlock b = firstBlock; b.isValid(); b = b.next()) {
            lines << b.text();
            if (b == lastBlock) break;
        }
        c.beginEditBlock();
        c.setPosition(lastBlock.position() + lastBlock.length() - 1);
        c.insertText(QLatin1Char('\n') + lines.join(QLatin1Char('\n')));
        c.endEditBlock();
        setTextCursor(c);
        return;
    }
    // Alt+Up / Alt+Down : move current line up or down
    if ((e->key() == Qt::Key_Up || e->key() == Qt::Key_Down) && (e->modifiers() & Qt::AltModifier) &&
        !(e->modifiers() & Qt::ControlModifier)) {
        const bool up = e->key() == Qt::Key_Up;
        QTextCursor c = textCursor();
        const QTextBlock cur = c.block();
        const QTextBlock neighbor = up ? cur.previous() : cur.next();
        if (!neighbor.isValid()) return;
        const int col = c.positionInBlock();
        const QString curText = cur.text();
        const QString neighborText = neighbor.text();
        c.beginEditBlock();
        auto replaceBlock = [](QTextBlock b, const QString& txt) {
            QTextCursor bc(b);
            bc.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            bc.insertText(txt);
        };
        replaceBlock(cur, neighborText);
        replaceBlock(neighbor, curText);
        c.endEditBlock();
        QTextCursor moved(neighbor);
        moved.setPosition(neighbor.position() + std::min<int>(col, static_cast<int>(curText.size())));
        setTextCursor(moved);
        return;
    }
    if ((e->modifiers() & Qt::ControlModifier) && !(e->modifiers() & Qt::AltModifier)) {
        if (e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal) {
            adjustFontSize(1.0);
            return;
        }
        if (e->key() == Qt::Key_Minus) {
            adjustFontSize(-1.0);
            return;
        }
        if (e->key() == Qt::Key_0) {
            resetFontSize();
            return;
        }
    }
    if (e->matches(QKeySequence::Save)) {
        if (!save()) QMessageBox::warning(this, tr("Save"), tr("Could not save %1.").arg(QFileInfo(path_).fileName()));
        return;
    }
    if ((e->key() == Qt::Key_Tab || e->key() == Qt::Key_Backtab) &&
        (e->modifiers() == Qt::NoModifier || e->modifiers() == Qt::ShiftModifier)) {
        QTextCursor c = textCursor();
        const bool back = e->key() == Qt::Key_Backtab || (e->modifiers() & Qt::ShiftModifier);
        if (c.hasSelection() || back) {
            const int startPos = std::min(c.anchor(), c.position());
            const int endPos = std::max(c.anchor(), c.position());
            QTextBlock firstBlock = document()->findBlock(startPos);
            QTextBlock lastBlock = document()->findBlock(
                endPos > startPos && document()->findBlock(endPos).position() == endPos ? endPos - 1 : endPos);
            c.beginEditBlock();
            for (QTextBlock b = firstBlock; b.isValid(); b = b.next()) {
                const QString line = b.text();
                if (back) {
                    int rm = 0;
                    if (line.startsWith(QLatin1Char('\t'))) rm = 1;
                    else while (rm < 4 && rm < line.size() && line.at(rm) == QLatin1Char(' ')) ++rm;
                    if (rm > 0) {
                        QTextCursor lc(b);
                        lc.setPosition(b.position() + rm, QTextCursor::KeepAnchor);
                        lc.removeSelectedText();
                    }
                } else {
                    QTextCursor lc(b);
                    lc.insertText(QStringLiteral("    "));
                }
                if (b == lastBlock) break;
            }
            c.endEditBlock();
            return;
        }
        // Code snippets on Tab (upd, str, col, fori, forp, exp, iff)
        if (isPlutoScript(path_)) {
            const QString before = c.block().text().left(c.positionInBlock());
            static const QRegularExpression wordTail(QStringLiteral("(?:^|\\s)([A-Za-z_]\\w*)$"));
            if (const auto m = wordTail.match(before); m.hasMatch()) {
                const QString key = m.captured(1);
                QString indent;
                for (QChar ch : c.block().text()) {
                    if (ch != QLatin1Char(' ') && ch != QLatin1Char('\t')) break;
                    indent += ch;
                }
                struct Snippet { const char* trigger; QString body; int cursorBack; };
                const std::vector<Snippet> snippets = {
                    {"upd", QStringLiteral("function update(dt)\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 4},
                    {"str", QStringLiteral("function start()\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 4},
                    {"col", QStringLiteral("function onCollision(other)\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 4},
                    {"fori", QStringLiteral("for i = 1, 10 do\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 4},
                    {"forp", QStringLiteral("for k, v in pairs(t) do\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 4},
                    {"iff", QStringLiteral("if  then\n%1    \n%1end").arg(indent), static_cast<int>(indent.size()) + 14},
                    {"exp", QStringLiteral("--@export name number = 1"), 0},
                };
                for (const Snippet& sn : snippets) {
                    if (key == QLatin1String(sn.trigger)) {
                        c.beginEditBlock();
                        c.setPosition(c.position() - static_cast<int>(key.size()), QTextCursor::KeepAnchor);
                        c.insertText(sn.body);
                        if (sn.cursorBack > 0) c.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, sn.cursorBack);
                        c.endEditBlock();
                        setTextCursor(c);
                        return;
                    }
                }
            }
        }
        insertPlainText(QStringLiteral("    "));
        return;
    }
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        const QString line = textCursor().block().text();
        QString indent;
        for (QChar c : line) {
            if (c != QLatin1Char(' ') && c != QLatin1Char('\t')) break;
            indent += c;
        }
        const QString trimmed = line.trimmed();
        static const QRegularExpression luaOpen(
            QStringLiteral("(?:^function\\b|^local\\s+function\\b|\\bthen$|\\bdo$|^else$|^repeat$|\\{$)"));
        const bool opensBlock = luaOpen.match(trimmed).hasMatch() && !trimmed.endsWith(QStringLiteral("end"));
        const bool opensEndBlock = opensBlock && !trimmed.endsWith(QLatin1Char('{')) && !trimmed.startsWith(QStringLiteral("else"));
        if (opensBlock) {
            indent += QStringLiteral("    ");
        }
        if (opensEndBlock && isPlutoScript(path_)) {
            const QString outerIndent = indent.chopped(4);
            const QTextBlock nextBlock = textCursor().block().next();
            const QString nextTrimmed = nextBlock.isValid() ? nextBlock.text().trimmed() : QString();
            const bool nextCloses = nextTrimmed.startsWith(QStringLiteral("end")) ||
                                    nextTrimmed.startsWith(QStringLiteral("else")) ||
                                    nextTrimmed.startsWith(QStringLiteral("elseif"));
            if (!nextCloses) {
                QTextCursor c = textCursor();
                c.beginEditBlock();
                c.insertText(QLatin1Char('\n') + indent + QLatin1Char('\n') + outerIndent + QStringLiteral("end"));
                c.movePosition(QTextCursor::Up);
                c.movePosition(QTextCursor::EndOfBlock);
                c.endEditBlock();
                setTextCursor(c);
                return;
            }
        }
        QPlainTextEdit::keyPressEvent(e);
        insertPlainText(indent);
        return;
    }
    // Backspace deletes matching empty pair: (), {}, [], "", ''
    if (e->key() == Qt::Key_Backspace && !textCursor().hasSelection()) {
        QTextCursor c = textCursor();
        const int pos = c.position();
        const QString docText = toPlainText();
        if (pos > 0 && pos < docText.size()) {
            const QChar a = docText.at(pos - 1);
            const QChar b = docText.at(pos);
            const bool pair = (a == QLatin1Char('(') && b == QLatin1Char(')')) ||
                              (a == QLatin1Char('[') && b == QLatin1Char(']')) ||
                              (a == QLatin1Char('{') && b == QLatin1Char('}')) ||
                              (a == QLatin1Char('"') && b == QLatin1Char('"')) ||
                              (a == QLatin1Char('\'') && b == QLatin1Char('\''));
            if (pair) {
                c.beginEditBlock();
                c.deletePreviousChar();
                c.deleteChar();
                c.endEditBlock();
                setTextCursor(c);
                return;
            }
        }
    }
    // Auto-close brackets/quotes and skip-over closing delimiter
    const QString typedChar = e->text();
    if ((e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) == 0 && typedChar.size() == 1 &&
        !textCursor().hasSelection()) {
        const QChar ch = typedChar.at(0);
        const int pos = textCursor().position();
        const QString docText = toPlainText();
        const QChar nextCh = pos < docText.size() ? docText.at(pos) : QChar();
        if ((ch == QLatin1Char(')') || ch == QLatin1Char(']') || ch == QLatin1Char('}') ||
             ch == QLatin1Char('"') || ch == QLatin1Char('\'')) &&
            nextCh == ch) {
            QTextCursor c = textCursor();
            c.movePosition(QTextCursor::Right);
            setTextCursor(c);
            return;
        }
        QChar closeCh;
        if (ch == QLatin1Char('(')) closeCh = QLatin1Char(')');
        else if (ch == QLatin1Char('[')) closeCh = QLatin1Char(']');
        else if (ch == QLatin1Char('{')) closeCh = QLatin1Char('}');
        else if (ch == QLatin1Char('"')) closeCh = QLatin1Char('"');
        else if (ch == QLatin1Char('\'')) closeCh = QLatin1Char('\'');
        if (!closeCh.isNull() && !nextCh.isLetterOrNumber() && nextCh != QLatin1Char('_')) {
            QTextCursor c = textCursor();
            c.beginEditBlock();
            c.insertText(QString(ch) + QString(closeCh));
            c.movePosition(QTextCursor::Left);
            c.endEditBlock();
            setTextCursor(c);
            if (ch == QLatin1Char('(')) showCallTip();
            else if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) showCompletions(false);
            return;
        }
    }
    if (e->key() == Qt::Key_BraceRight) {
        QTextCursor cursor = textCursor();
        const QString before = cursor.block().text().left(cursor.positionInBlock());
        if (before.trimmed().isEmpty() && before.endsWith(QStringLiteral("    "))) {
            for (int i = 0; i < 4; ++i) cursor.deletePreviousChar();
        }
    }
    QPlainTextEdit::keyPressEvent(e);
    const QString typed = e->text();
    const bool wordChar = !typed.isEmpty() && (typed.at(0).isLetterOrNumber() || typed.at(0) == QLatin1Char('_'));
    const bool trigger = typed == QLatin1String(".") || typed == QLatin1String(":") ||
                         typed == QLatin1String("\"") || typed == QLatin1String("'");
    if ((e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) == 0 &&
        (wordChar || trigger || (e->key() == Qt::Key_Backspace && completer_->popup()->isVisible()))) {
        showCompletions(false);
    } else if (completer_->popup()->isVisible() && e->key() != Qt::Key_Shift) {
        completer_->popup()->hide();
    }
    if (typed == QLatin1String("(") || typed == QLatin1String(",")) {
        showCallTip();
    } else if (typed == QLatin1String(")") || e->key() == Qt::Key_Escape) {
        QToolTip::hideText();
    }
}

void CodeEdit::adjustFontSize(double deltaPoints) {
    QFont f = font();
    const double cur = f.pointSizeF() > 0.0 ? f.pointSizeF() : defaultFontPt_;
    const double next = std::clamp(cur + deltaPoints, 6.0, 36.0);
    if (std::abs(next - cur) < 1e-3) return;
    f.setPointSizeF(next);
    setFont(f);
    setTabStopDistance(QFontMetricsF(f).horizontalAdvance(QLatin1Char(' ')) * 4);
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
    lineNumbers_->update();
}

void CodeEdit::resetFontSize() {
    QFont f = font();
    f.setPointSizeF(defaultFontPt_);
    setFont(f);
    setTabStopDistance(QFontMetricsF(f).horizontalAdvance(QLatin1Char(' ')) * 4);
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
    lineNumbers_->update();
}

void CodeEdit::wheelEvent(QWheelEvent* e) {
    if ((e->modifiers() & Qt::ControlModifier) != 0) {
        const int dy = e->angleDelta().y();
        if (dy != 0) {
            adjustFontSize(dy > 0 ? 1.0 : -1.0);
        }
        e->accept();
        return;
    }
    QPlainTextEdit::wheelEvent(e);
}

// ---- CodeEditorPanel -------------------------------------------------------------------------

CodeEditorPanel::CodeEditorPanel(QWidget* parent) : QWidget(parent), analyzer_(std::make_unique<PlutoAnalyzer>()) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    auto* bar = new QHBoxLayout;
    auto* save = new QPushButton(app::theme::icon(QStringLiteral("save")), tr("Save"));
    save->setToolTip(tr("Save the open file (Ctrl+S); saving a Pluto script reloads it automatically"));
    strictButton_ = new QPushButton(QStringLiteral("--!strict"));
    strictButton_->setCheckable(true);
    strictButton_->setToolTip(tr("Toggle Pluto strict checking (--!strict) for this script"));
    strictButton_->setStyleSheet(QStringLiteral(
        "QPushButton { padding: 4px 8px; font-family: monospace; font-size: 9pt; }"
        "QPushButton:checked { background: #26416b; border-color: #4f8cff; color: #dbe9ff; }"));
    connect(strictButton_, &QPushButton::clicked, this, &CodeEditorPanel::toggleStrictMode);
    diagBadge_ = new QLabel(tr("Pluto OK"));
    diagBadge_->setStyleSheet(QStringLiteral(
        "background: #182b20; border: 1px solid #2b5a3a; border-radius: 4px; "
        "padding: 2px 8px; color: #7be0a0; font-weight: 600; font-size: 8.5pt;"));
    diagBadge_->setToolTip(tr("Live Pluto syntax check status (press F8 to jump to next issue)"));
    diagBadge_->hide();
    collabBadge_ = new QLabel;
    collabBadge_->setObjectName(QStringLiteral("codeCollabBadge"));
    collabBadge_->setStyleSheet(QStringLiteral(
        "background: #1b2840; border: 1px solid #35588a; border-radius: 4px; "
        "padding: 2px 8px; color: #9bc1ff; font-weight: 600; font-size: 8.5pt;"));
    collabBadge_->hide();
    setMinimumWidth(180);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    status_ = new QLabel(tr("Open a Pluto script (.pluto / .lua) from Content Browser or Scripts > New Pluto Script."));
    status_->setProperty("muted", true);
    status_->setMinimumWidth(0);
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    status_->setToolTip(tr("Open a Pluto script (.pluto / .lua) from the Content Browser or Scripts > New Pluto Script. Click a line number to set a breakpoint."));
    placement_ = new QPushButton;
    connect(placement_, &QPushButton::clicked, this, &CodeEditorPanel::placementToggled);
    setInMainArea(false);
    bar->addWidget(save);
    bar->addWidget(strictButton_);
    bar->addWidget(diagBadge_);
    bar->addWidget(collabBadge_);
    bar->addWidget(status_, 1);
    bar->addWidget(placement_);
    layout->addLayout(bar);

    liveCheckTimer_ = new QTimer(this);
    liveCheckTimer_->setSingleShot(true);
    liveCheckTimer_->setInterval(300);
    connect(liveCheckTimer_, &QTimer::timeout, this, [this] {
        if (CodeEdit* edit = current(); edit != nullptr && isPlutoScript(edit->path())) {
            checkSyntax(edit);
        }
    });

    collabEditTimer_ = new QTimer(this);
    collabEditTimer_->setSingleShot(true);
    collabEditTimer_->setInterval(45);
    connect(collabEditTimer_, &QTimer::timeout, this, [this] {
        CodeEdit* edit = current();
        if (edit == nullptr || edit->isApplyingRemote()) return;
        const QString rel = relativePathOf(edit->path());
        if (!rel.isEmpty()) emit localCodeEdited(rel, edit->toPlainText(), false);
    });

    collabPresenceTimer_ = new QTimer(this);
    collabPresenceTimer_->setSingleShot(true);
    collabPresenceTimer_->setInterval(45);
    connect(collabPresenceTimer_, &QTimer::timeout, this, [this] {
        CodeEdit* edit = current();
        if (edit == nullptr) {
            emit localCodePresenceChanged(QString(), 1, 1, 1, 1, false, 1, 1, false);
            return;
        }
        const QString rel = relativePathOf(edit->path());
        const QTextCursor c = edit->textCursor();
        QTextCursor anchor = c;
        anchor.setPosition(c.anchor());
        const int mLine = edit->property("lumoraMouseLine").toInt();
        const int mCol = edit->property("lumoraMouseCol").toInt();
        const bool hasM = edit->property("lumoraHasMouse").toBool();
        emit localCodePresenceChanged(rel, c.blockNumber() + 1, c.positionInBlock() + 1, anchor.blockNumber() + 1,
                                      anchor.positionInBlock() + 1, hasM, std::max(1, mLine), std::max(1, mCol),
                                      localTyping_);
    });

    typingDecayTimer_ = new QTimer(this);
    typingDecayTimer_->setSingleShot(true);
    typingDecayTimer_->setInterval(1500);
    connect(typingDecayTimer_, &QTimer::timeout, this, [this] {
        if (!localTyping_) return;
        localTyping_ = false;
        schedulePresenceBroadcast(false);
    });

    // Lua Debugger bar (visible while paused at a breakpoint / step).
    debugBar_ = new QWidget;
    debugBar_->setStyleSheet(QStringLiteral(
        "QWidget { background: #2b2416; border: 1px solid #6b5320; border-radius: 5px; }"
        "QLabel { border: none; color: #f6d365; font-weight: 600; }"
        "QToolButton { background: #3a301d; border: 1px solid #755b26; border-radius: 4px; padding: 3px 8px; color: #f4f6f9; }"
        "QToolButton:hover { background: #4c3f24; }"));
    auto* dbLayout = new QHBoxLayout(debugBar_);
    dbLayout->setContentsMargins(8, 4, 8, 4);
    dbLayout->setSpacing(6);
    debugLabel_ = new QLabel(tr("Paused"));
    dbLayout->addWidget(debugLabel_, 1);
    auto addDbgBtn = [&](const QString& text, const QString& tip, pluto_debug::Action action) {
        auto* b = new QToolButton;
        b->setText(text);
        b->setToolTip(tip);
        connect(b, &QToolButton::clicked, this, [this, action] { emit debugActionRequested(action); });
        dbLayout->addWidget(b);
    };
    addDbgBtn(tr("▶ Continue"), tr("Resume execution until next breakpoint (F5)"), pluto_debug::Action::Continue);
    addDbgBtn(tr("↷ Step Over"), tr("Run next line in this function (F10)"), pluto_debug::Action::StepOver);
    addDbgBtn(tr("↓ Step Into"), tr("Step into function call (F11)"), pluto_debug::Action::StepInto);
    addDbgBtn(tr("↑ Step Out"), tr("Run until leaving current function (Shift+F11)"), pluto_debug::Action::StepOut);
    debugBar_->hide();
    layout->addWidget(debugBar_);

    tabs_ = new QTabWidget;
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    tabs_->setDocumentMode(true);

    bottomTabs_ = new QTabWidget;
    bottomTabs_->setDocumentMode(true);
    diagnostics_ = new QListWidget;
    diagnostics_->setObjectName(QStringLiteral("plutoDiagnostics"));
    diagnostics_->setToolTip(tr("Double-click a Pluto error or warning to jump to its line"));
    variables_ = new QTreeWidget;
    variables_->setObjectName(QStringLiteral("plutoVariables"));
    variables_->setHeaderLabels({tr("Variable"), tr("Value"), tr("Type")});
    variables_->header()->setStretchLastSection(true);
    variables_->setColumnWidth(0, 150);
    variables_->setColumnWidth(1, 220);
    callStack_ = new QListWidget;
    callStack_->setObjectName(QStringLiteral("plutoCallStack"));
    callStack_->setToolTip(tr("Double-click a frame to jump to its line"));
    bottomTabs_->addTab(diagnostics_, tr("Diagnostics"));
    bottomTabs_->addTab(variables_, tr("Variables"));
    bottomTabs_->addTab(callStack_, tr("Call Stack"));
    bottomTabs_->hide();

    auto* split = new QSplitter(Qt::Vertical);
    split->addWidget(tabs_);
    split->addWidget(bottomTabs_);
    split->setStretchFactor(0, 4);
    split->setStretchFactor(1, 1);
    layout->addWidget(split, 1);

    connect(save, &QPushButton::clicked, this, [this] {
        if (CodeEdit* edit = current()) edit->save();
    });
    connect(tabs_, &QTabWidget::tabCloseRequested, this, &CodeEditorPanel::closeTab);
    connect(tabs_, &QTabWidget::currentChanged, this, [this] {
        updateStrictButton();
        schedulePresenceBroadcast(false);
        if (CodeEdit* edit = current(); edit != nullptr && isPlutoScript(edit->path())) {
            checkSyntax(edit);
        } else {
            diagnostics_->clear();
            errorCount_ = 0;
            warningCount_ = 0;
            diagBadge_->hide();
            updateBottomPaneVisibility();
        }
    });
    connect(diagnostics_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        if (item == nullptr) return;
        const QString file = item->data(Qt::UserRole).toString();
        if (file.isEmpty()) return;
        if (CodeEdit* edit = openFile(file, item->data(Qt::UserRole + 1).toInt())) {
            const int col = item->data(Qt::UserRole + 2).toInt();
            if (col > 0) edit->goToLine(item->data(Qt::UserRole + 1).toInt(), col);
        }
    });
    connect(callStack_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        if (item == nullptr) return;
        const QString file = item->data(Qt::UserRole).toString();
        if (file.isEmpty() || !QFileInfo::exists(file)) return;
        openFile(file, item->data(Qt::UserRole + 1).toInt());
    });
    updateStrictButton();
}

void CodeEditorPanel::setProjectRoot(const QString& root) {
    projectRoot_ = QFileInfo(root).absoluteFilePath();
    analyzer_->setProjectRoot(app::toPath(root));
}

void CodeEditorPanel::setDynamicProviders(CodeEdit::StringListProvider tagsProvider,
                                          CodeEdit::StringListProvider uiWidgetsProvider,
                                          CodeEdit::StringListProvider layersProvider) {
    tagsProvider_ = std::move(tagsProvider);
    uiWidgetsProvider_ = std::move(uiWidgetsProvider);
    layersProvider_ = std::move(layersProvider);
    for (int i = 0; i < tabs_->count(); ++i) {
        if (auto* edit = qobject_cast<CodeEdit*>(tabs_->widget(i))) {
            edit->setDynamicProviders(tagsProvider_, uiWidgetsProvider_, layersProvider_);
        }
    }
}

QString CodeEditorPanel::relativePathOf(const QString& absolutePath) const {
    if (projectRoot_.isEmpty() || absolutePath.isEmpty()) return {};
    QString rel = QDir(projectRoot_).relativeFilePath(QFileInfo(absolutePath).absoluteFilePath());
    rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (rel.startsWith(QLatin1String(".."))) return {};
    return rel;
}

QString CodeEditorPanel::activeRelativeFile() const {
    CodeEdit* edit = current();
    return edit != nullptr ? relativePathOf(edit->path()) : QString();
}

void CodeEditorPanel::schedulePresenceBroadcast(bool typing) {
    if (typing) {
        localTyping_ = true;
        typingDecayTimer_->start();
    }
    if (!collabPresenceTimer_->isActive()) collabPresenceTimer_->start();
}

void CodeEditorPanel::setRemoteCodePresence(const std::vector<RemoteCodeCursor>& cursors) {
    remoteCursors_ = cursors;
    applyRemoteCursorsToTabs();
}

void CodeEditorPanel::applyRemoteCursorsToTabs() {
    QStringList liveSummary;
    for (const RemoteCodeCursor& rc : remoteCursors_) {
        if (rc.file.isEmpty()) continue;
        const QString fname = QFileInfo(rc.file).fileName();
        liveSummary << (rc.typing ? tr("%1 is typing in %2:%3").arg(rc.name, fname).arg(rc.line)
                                  : tr("%1 in %2:%3").arg(rc.name, fname).arg(rc.line));
    }
    if (liveSummary.isEmpty()) {
        collabBadge_->hide();
    } else {
        collabBadge_->setText(QStringLiteral("● ") + liveSummary.join(QStringLiteral("  ·  ")));
        collabBadge_->show();
    }

    for (int i = 0; i < tabs_->count(); ++i) {
        auto* edit = qobject_cast<CodeEdit*>(tabs_->widget(i));
        if (edit == nullptr) continue;
        const QString rel = relativePathOf(edit->path());
        std::vector<RemoteCodeCursor> matching;
        for (const RemoteCodeCursor& rc : remoteCursors_) {
            if (!rel.isEmpty() && rc.file == rel) matching.push_back(rc);
        }
        edit->setRemoteCursors(std::move(matching));
        updateTabTitle(edit);
    }
}

void CodeEditorPanel::applyRemoteCodeEdit(const QString& relativePath, const QString& content, bool saved) {
    if (relativePath.isEmpty()) return;
    bool appliedToTab = false;
    for (int i = 0; i < tabs_->count(); ++i) {
        auto* edit = qobject_cast<CodeEdit*>(tabs_->widget(i));
        if (edit == nullptr) continue;
        if (relativePathOf(edit->path()) == relativePath) {
            edit->applyRemoteContent(content, saved);
            if (edit == current() && isPlutoScript(edit->path())) liveCheckTimer_->start();
            appliedToTab = true;
        }
    }
    if (!appliedToTab && saved && !projectRoot_.isEmpty()) {
        const QString abs = QDir(projectRoot_).filePath(relativePath);
        QDir().mkpath(QFileInfo(abs).absolutePath());
        QSaveFile file(abs);
        if (file.open(QIODevice::WriteOnly) && file.write(content.toUtf8()) >= 0) file.commit();
    }
}

bool CodeEditorPanel::reloadFileIfClean(const QString& path) {
    const QString absolute = QFileInfo(path).absoluteFilePath();
    const std::string targetKey = pluto_debug::keyOf(app::toPath(absolute));
    for (int i = 0; i < tabs_->count(); ++i) {
        auto* edit = qobject_cast<CodeEdit*>(tabs_->widget(i));
        if (edit == nullptr || pluto_debug::keyOf(app::toPath(edit->path())) != targetKey) continue;
        if (edit->document()->isModified()) return false;
        QFile file(absolute);
        if (!file.open(QIODevice::ReadOnly)) return false;
        const QString content = QString::fromUtf8(file.readAll());
        if (content == edit->toPlainText()) return false;
        edit->applyRemoteContent(content, true);
        if (edit == current() && isPlutoScript(edit->path())) liveCheckTimer_->start();
        return true;
    }
    return false;
}

CodeEdit* CodeEditorPanel::current() const { return qobject_cast<CodeEdit*>(tabs_->currentWidget()); }

int CodeEditorPanel::openFileCount() const { return tabs_->count(); }
int CodeEditorPanel::diagnosticCount() const { return diagnostics_->count(); }

void CodeEditorPanel::setInMainArea(bool inMainArea) {
    placement_->setText(inMainArea ? tr("Back to Dock") : tr("Open in Main Area"));
    placement_->setToolTip(inMainArea ? tr("Move the code editor back to its panel")
                                      : tr("Edit code in the middle of the editor, in a tab next to the scene"));
}

void CodeEditorPanel::updateBottomPaneVisibility() {
    bottomTabs_->setVisible(debugPaused_ || diagnostics_->count() > 0);
}

void CodeEditorPanel::updateStrictButton() {
    CodeEdit* edit = current();
    const bool Pluto = edit != nullptr && isPlutoScript(edit->path());
    strictButton_->setEnabled(Pluto);
    if (!Pluto) {
        strictButton_->setChecked(false);
        return;
    }
    const QString firstLine = edit->document()->firstBlock().text().trimmed();
    strictButton_->setChecked(firstLine == QLatin1String("--!strict"));
}

void CodeEditorPanel::toggleStrictMode() {
    CodeEdit* edit = current();
    if (edit == nullptr || !isPlutoScript(edit->path())) return;
    QTextCursor c(edit->document());
    c.beginEditBlock();
    const QTextBlock first = edit->document()->firstBlock();
    const QString text = first.text().trimmed();
    if (text == QLatin1String("--!strict") || text == QLatin1String("--!nonstrict") || text == QLatin1String("--!nocheck")) {
        c.setPosition(first.position());
        c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        if (text == QLatin1String("--!strict")) {
            // Remove the line cleanly.
            if (first.next().isValid()) c.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
            c.removeSelectedText();
        } else {
            c.insertText(QStringLiteral("--!strict"));
        }
    } else {
        c.setPosition(0);
        c.insertText(QStringLiteral("--!strict\n"));
    }
    c.endEditBlock();
    updateStrictButton();
    checkSyntax(edit);
}

CodeEdit* CodeEditorPanel::openFile(const QString& path, int line) {
    const QString absolute = QFileInfo(path).absoluteFilePath();
    const std::string targetKey = pluto_debug::keyOf(app::toPath(absolute));
    for (int i = 0; i < tabs_->count(); ++i) {
        auto* edit = qobject_cast<CodeEdit*>(tabs_->widget(i));
        if (edit != nullptr && pluto_debug::keyOf(app::toPath(edit->path())) == targetKey) {
            tabs_->setCurrentIndex(i);
            if (line > 0) edit->goToLine(line);
            return edit;
        }
    }
    auto* edit = new CodeEdit(absolute);
    edit->setAnalyzer(analyzer_.get());
    edit->setDynamicProviders(tagsProvider_, uiWidgetsProvider_, layersProvider_);
    const int index = tabs_->addTab(edit, QFileInfo(absolute).fileName());
    tabs_->setTabToolTip(index, absolute);
    tabs_->setCurrentIndex(index);
    connect(edit->document(), &QTextDocument::modificationChanged, this, [this, edit] { updateTabTitle(edit); });
    connect(edit, &QPlainTextEdit::textChanged, this, [this, edit] {
        if (edit == current() && isPlutoScript(edit->path())) {
            updateStrictButton();
            liveCheckTimer_->start();
        }
        if (!edit->isApplyingRemote() && edit == current()) {
            collabEditTimer_->start();
            schedulePresenceBroadcast(true);
        }
    });
    connect(edit, &CodeEdit::localPresenceChanged, this,
            [this, edit](int, int, int, int, bool hasMouse, int mouseLine, int mouseCol) {
                edit->setProperty("lumoraHasMouse", hasMouse);
                edit->setProperty("lumoraMouseLine", mouseLine);
                edit->setProperty("lumoraMouseCol", mouseCol);
                if (edit == current()) schedulePresenceBroadcast(false);
            });
    connect(edit, &CodeEdit::breakpointsChanged, this, [](const QString& file, const std::set<int>& lines) {
        pluto_debug::setBreakpoints(pluto_debug::keyOf(app::toPath(file)), lines);
    });
    connect(edit, &CodeEdit::saved, this, [this, edit](const QString& file) {
        liveCheckTimer_->stop();
        collabEditTimer_->stop();
        const QString rel = relativePathOf(file);
        if (!rel.isEmpty()) emit localCodeEdited(rel, edit->toPlainText(), true);
        if (isPlutoScript(file)) {
            if (checkSyntax(edit)) {
                status_->setText(tr("Saved %1 — Pluto OK (auto-reloads in Play mode)").arg(QFileInfo(file).fileName()));
            }
        } else {
            status_->setText(tr("Saved %1").arg(QFileInfo(file).fileName()));
        }
        emit fileSaved(file);
    });
    if (line > 0) edit->goToLine(line);
    updateStrictButton();
    applyRemoteCursorsToTabs();
    schedulePresenceBroadcast(false);
    if (isPlutoScript(absolute)) checkSyntax(edit);
    return edit;
}

bool CodeEditorPanel::checkSyntax(CodeEdit* edit) {
    if (edit == nullptr) edit = current();
    diagnostics_->clear();
    errorCount_ = 0;
    warningCount_ = 0;
    if (edit == nullptr || !isPlutoScript(edit->path())) {
        diagBadge_->hide();
        updateBottomPaneVisibility();
        return true;
    }
    const std::string code = edit->toPlainText().toStdString();
    const std::string fileName = QFileInfo(edit->path()).fileName().toStdString();
    const std::string fullPath = edit->path().toStdString();

    std::vector<PlutoDiagnostic> diags = analyzer_->analyze(fullPath, code);

    // Also run the Pluto bytecode compiler check so any compiler-only diagnostic is always surfaced.
    std::string compileErr;
    if (!PlutoHost::checkSyntax(code, fileName, compileErr)) {
        const QString msg = QString::fromStdString(compileErr);
        static const QRegularExpression luaErr(QStringLiteral(R"(:(\d+):\s*([^\r\n]*))"));
        int line = 1;
        QString detail = msg;
        if (const auto m = luaErr.match(msg); m.hasMatch()) {
            line = m.captured(1).toInt();
            detail = m.captured(2);
        }
        const bool alreadyReported = std::any_of(diags.begin(), diags.end(), [&](const PlutoDiagnostic& d) {
            return d.isError && d.line == line;
        });
        if (!alreadyReported) {
            diags.insert(diags.begin(), PlutoDiagnostic{line, 1, line, 2, true, "SyntaxError", detail.toStdString()});
        }
    }

    edit->setDiagnostics(diags);

    const QString shortName = QFileInfo(edit->path()).fileName();
    for (const PlutoDiagnostic& d : diags) {
        if (d.isError) ++errorCount_;
        else ++warningCount_;
        auto* item = new QListWidgetItem(
            app::theme::icon(d.isError ? QStringLiteral("error") : QStringLiteral("warning")),
            QStringLiteral("%1:%2:%3  [%4] %5")
                .arg(shortName)
                .arg(d.line)
                .arg(d.column)
                .arg(QString::fromStdString(d.code), QString::fromStdString(d.message)));
        item->setData(Qt::UserRole, edit->path());
        item->setData(Qt::UserRole + 1, d.line);
        item->setData(Qt::UserRole + 2, d.column);
        diagnostics_->addItem(item);
    }

    diagBadge_->show();
    if (errorCount_ > 0) {
        diagBadge_->setText(warningCount_ > 0 ? tr("%1 err · %2 warn").arg(errorCount_).arg(warningCount_)
                                              : tr("%1 error(s)").arg(errorCount_));
        diagBadge_->setStyleSheet(QStringLiteral(
            "background: #351b1b; border: 1px solid #753030; border-radius: 4px; "
            "padding: 2px 8px; color: #f48787; font-weight: 600; font-size: 8.5pt;"));
        bottomTabs_->setCurrentWidget(diagnostics_);
        status_->setText(tr("Pluto: %1 error(s) in %2 (line %3)")
                             .arg(errorCount_)
                             .arg(shortName)
                             .arg(diags.front().line));
    } else if (warningCount_ > 0) {
        diagBadge_->setText(tr("%1 warning(s)").arg(warningCount_));
        diagBadge_->setStyleSheet(QStringLiteral(
            "background: #2f2616; border: 1px solid #6b5320; border-radius: 4px; "
            "padding: 2px 8px; color: #f6d365; font-weight: 600; font-size: 8.5pt;"));
        status_->setText(tr("Pluto: %1 warning(s) in %2").arg(warningCount_).arg(shortName));
    } else {
        diagBadge_->setText(tr("Pluto OK"));
        diagBadge_->setStyleSheet(QStringLiteral(
            "background: #182b20; border: 1px solid #2b5a3a; border-radius: 4px; "
            "padding: 2px 8px; color: #7be0a0; font-weight: 600; font-size: 8.5pt;"));
    }

    updateBottomPaneVisibility();
    return errorCount_ == 0;
}

void CodeEditorPanel::setDebugPaused(const pluto_debug::PauseState& state) {
    debugPaused_ = true;
    for (int i = 0; i < tabs_->count(); ++i) {
        if (auto* e = qobject_cast<CodeEdit*>(tabs_->widget(i))) e->setPausedLine(0);
    }
    const QString file = QString::fromStdString(state.file);
    if (QFileInfo::exists(file)) {
        if (CodeEdit* edit = openFile(file, state.line)) edit->setPausedLine(state.line);
    }
    debugLabel_->setText(tr("Paused at %1:%2").arg(QFileInfo(file).fileName()).arg(state.line));
    debugBar_->show();

    // Populate Locals and self fields.
    variables_->clear();
    auto* localsGroup = new QTreeWidgetItem(variables_, {tr("Locals"), {}, {}});
    for (const pluto_debug::LocalVar& v : state.locals) {
        new QTreeWidgetItem(localsGroup,
                            {QString::fromStdString(v.name), QString::fromStdString(v.value), QString::fromStdString(v.type)});
    }
    localsGroup->setExpanded(true);
    if (!state.selfFields.empty()) {
        auto* selfGroup = new QTreeWidgetItem(variables_, {tr("self"), {}, QStringLiteral("table")});
        for (const pluto_debug::LocalVar& f : state.selfFields) {
            new QTreeWidgetItem(selfGroup,
                                {QString::fromStdString(f.name), QString::fromStdString(f.value), QString::fromStdString(f.type)});
        }
        selfGroup->setExpanded(true);
    }

    // Populate Call Stack.
    callStack_->clear();
    for (const pluto_debug::StackFrame& frame : state.stack) {
        const QString fpath = QString::fromStdString(frame.file);
        auto* item = new QListWidgetItem(
            QStringLiteral("%1   (%2:%3)").arg(QString::fromStdString(frame.function), QFileInfo(fpath).fileName()).arg(frame.line));
        item->setData(Qt::UserRole, fpath);
        item->setData(Qt::UserRole + 1, frame.line);
        callStack_->addItem(item);
    }
    bottomTabs_->setCurrentWidget(variables_);
    updateBottomPaneVisibility();
}

void CodeEditorPanel::clearDebugPaused() {
    debugPaused_ = false;
    debugBar_->hide();
    for (int i = 0; i < tabs_->count(); ++i) {
        if (auto* e = qobject_cast<CodeEdit*>(tabs_->widget(i))) e->setPausedLine(0);
    }
    variables_->clear();
    callStack_->clear();
    updateBottomPaneVisibility();
}

void CodeEditorPanel::updateTabTitle(CodeEdit* edit) {
    const int index = tabs_->indexOf(edit);
    if (index < 0) return;
    QString title = QFileInfo(edit->path()).fileName() + (edit->document()->isModified() ? QStringLiteral(" *") : QString());
    if (!edit->remoteCursors().empty()) {
        QStringList names;
        for (const RemoteCodeCursor& rc : edit->remoteCursors()) names << rc.name;
        title += QStringLiteral(" [") + names.join(QStringLiteral(", ")) + QLatin1Char(']');
        tabs_->setTabToolTip(index, edit->path() + QStringLiteral("\nCollaborators: ") + names.join(QStringLiteral(", ")));
    } else {
        tabs_->setTabToolTip(index, edit->path());
    }
    tabs_->setTabText(index, title);
}

bool CodeEditorPanel::closeTab(int index) {
    auto* edit = qobject_cast<CodeEdit*>(tabs_->widget(index));
    if (edit != nullptr && edit->document()->isModified()) {
        const auto answer = QMessageBox::question(this, tr("Close"), tr("Save changes to %1?").arg(QFileInfo(edit->path()).fileName()),
                                                  QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        if (answer == QMessageBox::Cancel) return false;
        if (answer == QMessageBox::Save && !edit->save()) return false;
    }
    tabs_->removeTab(index);
    delete edit;
    return true;
}

bool CodeEditorPanel::hasUnsavedChanges() const {
    for (int i = 0; i < tabs_->count(); ++i) {
        if (auto* edit = qobject_cast<CodeEdit*>(tabs_->widget(i)); edit != nullptr && edit->document()->isModified()) return true;
    }
    return false;
}

bool CodeEditorPanel::saveAll() {
    bool ok = true;
    for (int i = 0; i < tabs_->count(); ++i) {
        if (auto* edit = qobject_cast<CodeEdit*>(tabs_->widget(i)); edit != nullptr && edit->document()->isModified()) {
            ok = edit->save() && ok;
        }
    }
    return ok;
}

} // namespace lumora::editor

