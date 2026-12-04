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
        "and", "break", "continue", "do", "else", "elseif", "end", "export", "false", "for", "function",
        "if", "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "type", "typeof",
        "until", "while"};
    return words;
}

bool isLuauScript(const QString& path) {
    return path.endsWith(QLatin1String(".luau"), Qt::CaseInsensitive) ||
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
        setToolTip(QObject::tr("Click a line number to toggle a Luau breakpoint (F9)"));
    }
    [[nodiscard]] QSize sizeHint() const override { return {editor_->lineNumberAreaWidth(), 0}; }

protected:
    void paintEvent(QPaintEvent* event) override { editor_->paintLineNumbers(event); }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && isLuauScript(editor_->path())) {
            const int line = editor_->lineAtY(static_cast<int>(event->position().y()));
            if (line > 0) editor_->toggleBreakpoint(line);
        }
    }

private:
    CodeEdit* editor_;
};

} // namespace

// ---- LuaHighlighter --------------------------------------------------------------------------

LuaHighlighter::LuaHighlighter(QTextDocument* document, bool json) : QSyntaxHighlighter(document) {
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
    const QStringList api = {"Behaviour", "vec3", "self", "extend", "start", "update", "onCollision", "onRpc",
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

void LuaHighlighter::highlightBlock(const QString& text) {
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
    mono.setPointSizeF(std::max(mono.pointSizeF(), 10.0));
    setFont(mono);
    setTabStopDistance(QFontMetricsF(mono).horizontalAdvance(QLatin1Char(' ')) * 4);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    lineNumbers_ = new LineNumberArea(this);
    connect(this, &QPlainTextEdit::blockCountChanged, this, [this] { setViewportMargins(lineNumberAreaWidth(), 0, 0, 0); });
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& rect, int dy) {
        if (dy != 0) {
            lineNumbers_->scroll(0, dy);
        } else {
            lineNumbers_->update(0, rect.y(), lineNumbers_->width(), rect.height());
        }
    });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEdit::highlightCurrentLine);
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
    new LuaHighlighter(document(), isJsonLike(path_));
    completions_ = new QStandardItemModel(this);
    completer_ = new QCompleter(completions_, this);
    completer_->setWidget(this);
    completer_->setCompletionMode(QCompleter::PopupCompletion);
    completer_->setCompletionRole(kMatchRole);
    completer_->setCaseSensitivity(Qt::CaseInsensitive);
    completer_->setFilterMode(Qt::MatchStartsWith);
    completer_->setMaxVisibleItems(12);
    connect(completer_, qOverload<const QModelIndex&>(&QCompleter::activated), this, &CodeEdit::insertCompletion);
    if (isLuauScript(path_)) {
        breakpoints_ = lua_debug::breakpoints(lua_debug::keyOf(app::toPath(path_)));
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
            for (const LuauDiagnostic& d : diagnostics_) {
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

void CodeEdit::setDiagnostics(std::vector<LuauDiagnostic> diagnostics) {
    diagnostics_ = std::move(diagnostics);
    highlightCurrentLine();
}

void CodeEdit::jumpToNextDiagnostic() {
    if (diagnostics_.empty()) return;
    const int curLine = textCursor().blockNumber() + 1;
    const int curCol = textCursor().positionInBlock() + 1;
    const LuauDiagnostic* target = &diagnostics_.front();
    for (const LuauDiagnostic& d : diagnostics_) {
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
    for (const LuauDiagnostic& d : diagnostics_) {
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
    if (e->type() == QEvent::ToolTip && isLuauScript(path_)) {
        auto* help = static_cast<QHelpEvent*>(e);
        const QTextCursor tc = cursorForPosition(help->pos());
        const int lineNo = tc.blockNumber() + 1;
        const int colNo = tc.positionInBlock() + 1;
        QStringList tips;
        for (const LuauDiagnostic& d : diagnostics_) {
            const bool inside = (lineNo > d.line || (lineNo == d.line && colNo >= d.column)) &&
                                (lineNo < d.endLine || (lineNo == d.endLine && colNo <= std::max(d.endColumn, d.column + 1)));
            if (inside) {
                tips << QStringLiteral("[%1] %2")
                            .arg(QString::fromStdString(d.code), QString::fromStdString(d.message));
            }
        }
        if (tips.isEmpty() && analyzer_ != nullptr) {
            if (auto ty = analyzer_->hoverType(path_.toStdString(), toPlainText().toStdString(), lineNo, colNo)) {
                tips << QStringLiteral("Luau type: %1").arg(QString::fromStdString(*ty));
            }
        }
        if (!tips.isEmpty()) {
            QToolTip::showText(help->globalPos(), tips.join(QLatin1Char('\n')), this);
            return true;
        }
        QToolTip::hideText();
    }
    return QPlainTextEdit::viewportEvent(e);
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
    static const QRegularExpression method(QStringLiteral("(?:\\b[A-Za-z_]\\w*|\\)|\\]):(\\w*)$"));
    static const QRegularExpression member(QStringLiteral("(?:\\b[A-Za-z_]\\w*|\\)|\\])\\.(\\w*)$"));
    static const QRegularExpression plain(QStringLiteral("\\b([A-Za-z_]\\w*)$"));

    QString prefix;
    std::vector<Scope> scopes;
    bool documentWords = false;
    bool insideString = false;

    if (const auto m = keyCall.match(before); m.hasMatch()) {
        prefix = m.captured(1);
        scopes = {Scope::Key};
        insideString = true;
    } else if (const auto m2 = mouseCall.match(before); m2.hasMatch()) {
        prefix = m2.captured(1);
        scopes = {Scope::MouseButton};
        insideString = true;
    } else {
        if (before.count(QLatin1Char('"')) % 2 == 1 || before.count(QLatin1Char('\'')) % 2 == 1) {
            completer_->popup()->hide();
            return;
        }
        if (const auto m3 = method.match(before); m3.hasMatch()) {
            prefix = m3.captured(1);
            scopes = {Scope::Behaviour, Scope::Member};
        } else if (const auto m4 = member.match(before); m4.hasMatch() && !before.endsWith(QStringLiteral(".."))) {
            prefix = m4.captured(1);
            scopes = {Scope::Member};
        } else if (const auto m5 = plain.match(before); m5.hasMatch() || forced) {
            prefix = m5.hasMatch() ? m5.captured(1) : QString();
            if (!forced && prefix.size() < 3) {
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
    // Type-aware completions from Luau.Analysis first (real inferred fields, locals, modules & types).
    if (!insideString && analyzer_ != nullptr && isLuauScript(path_)) {
        const int lineNo = cursor.blockNumber() + 1;
        const int colNo = cursor.positionInBlock() + 1;
        const auto inferred = analyzer_->complete(path_.toStdString(), toPlainText().toStdString(), lineNo, colNo);
        for (const LuauCompletion& c : inferred) {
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
                (entry.scope == Scope::Global && signature.endsWith(QLatin1Char(')')));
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
    if (insert.endsWith(QStringLiteral("()")) && !signature.contains(QStringLiteral("()"))) {
        cursor.movePosition(QTextCursor::Left);
    }
    setTextCursor(cursor);
}

void CodeEdit::keyPressEvent(QKeyEvent* e) {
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
    if (e->key() == Qt::Key_F9 && isLuauScript(path_)) {
        toggleBreakpoint(textCursor().blockNumber() + 1);
        return;
    }
    if (e->key() == Qt::Key_F8 && isLuauScript(path_)) {
        jumpToNextDiagnostic();
        return;
    }
    if (e->key() == Qt::Key_Space && (e->modifiers() & Qt::ControlModifier)) {
        showCompletions(true);
        return;
    }
    if (e->matches(QKeySequence::Save)) {
        if (!save()) QMessageBox::warning(this, tr("Save"), tr("Could not save %1.").arg(QFileInfo(path_).fileName()));
        return;
    }
    if (e->key() == Qt::Key_Tab && e->modifiers() == Qt::NoModifier) {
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
        if (luaOpen.match(trimmed).hasMatch() && !trimmed.endsWith(QStringLiteral("end"))) {
            indent += QStringLiteral("    ");
        }
        QPlainTextEdit::keyPressEvent(e);
        insertPlainText(indent);
        return;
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
}

// ---- CodeEditorPanel -------------------------------------------------------------------------

CodeEditorPanel::CodeEditorPanel(QWidget* parent) : QWidget(parent), analyzer_(std::make_unique<LuauAnalyzer>()) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    auto* bar = new QHBoxLayout;
    auto* save = new QPushButton(app::theme::icon(QStringLiteral("save")), tr("Save"));
    save->setToolTip(tr("Save the open file (Ctrl+S); saving a Luau script reloads it automatically"));
    strictButton_ = new QPushButton(QStringLiteral("--!strict"));
    strictButton_->setCheckable(true);
    strictButton_->setToolTip(tr("Toggle Luau strict type checking (--!strict) for this script"));
    strictButton_->setStyleSheet(QStringLiteral(
        "QPushButton { padding: 4px 8px; font-family: monospace; font-size: 9pt; }"
        "QPushButton:checked { background: #26416b; border-color: #4f8cff; color: #dbe9ff; }"));
    connect(strictButton_, &QPushButton::clicked, this, &CodeEditorPanel::toggleStrictMode);
    diagBadge_ = new QLabel(tr("Luau OK"));
    diagBadge_->setStyleSheet(QStringLiteral(
        "background: #182b20; border: 1px solid #2b5a3a; border-radius: 4px; "
        "padding: 2px 8px; color: #7be0a0; font-weight: 600; font-size: 8.5pt;"));
    diagBadge_->setToolTip(tr("Live Luau type & syntax check status (press F8 to jump to next issue)"));
    diagBadge_->hide();
    status_ = new QLabel(tr("Open a Luau script (.luau / .lua) from the Content Browser or Scripts > New Luau Script. Click a line number to set a breakpoint."));
    status_->setProperty("muted", true);
    placement_ = new QPushButton;
    connect(placement_, &QPushButton::clicked, this, &CodeEditorPanel::placementToggled);
    setInMainArea(false);
    bar->addWidget(save);
    bar->addWidget(strictButton_);
    bar->addWidget(diagBadge_);
    bar->addWidget(status_, 1);
    bar->addWidget(placement_);
    layout->addLayout(bar);

    liveCheckTimer_ = new QTimer(this);
    liveCheckTimer_->setSingleShot(true);
    liveCheckTimer_->setInterval(300);
    connect(liveCheckTimer_, &QTimer::timeout, this, [this] {
        if (CodeEdit* edit = current(); edit != nullptr && isLuauScript(edit->path())) {
            checkSyntax(edit);
        }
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
    auto addDbgBtn = [&](const QString& text, const QString& tip, lua_debug::Action action) {
        auto* b = new QToolButton;
        b->setText(text);
        b->setToolTip(tip);
        connect(b, &QToolButton::clicked, this, [this, action] { emit debugActionRequested(action); });
        dbLayout->addWidget(b);
    };
    addDbgBtn(tr("▶ Continue"), tr("Resume execution until next breakpoint (F5)"), lua_debug::Action::Continue);
    addDbgBtn(tr("↷ Step Over"), tr("Run next line in this function (F10)"), lua_debug::Action::StepOver);
    addDbgBtn(tr("↓ Step Into"), tr("Step into function call (F11)"), lua_debug::Action::StepInto);
    addDbgBtn(tr("↑ Step Out"), tr("Run until leaving current function (Shift+F11)"), lua_debug::Action::StepOut);
    debugBar_->hide();
    layout->addWidget(debugBar_);

    tabs_ = new QTabWidget;
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    tabs_->setDocumentMode(true);

    bottomTabs_ = new QTabWidget;
    bottomTabs_->setDocumentMode(true);
    diagnostics_ = new QListWidget;
    diagnostics_->setObjectName(QStringLiteral("luaDiagnostics"));
    diagnostics_->setToolTip(tr("Double-click a Luau error or warning to jump to its line"));
    variables_ = new QTreeWidget;
    variables_->setObjectName(QStringLiteral("luaVariables"));
    variables_->setHeaderLabels({tr("Variable"), tr("Value"), tr("Type")});
    variables_->header()->setStretchLastSection(true);
    variables_->setColumnWidth(0, 150);
    variables_->setColumnWidth(1, 220);
    callStack_ = new QListWidget;
    callStack_->setObjectName(QStringLiteral("luaCallStack"));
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
        if (CodeEdit* edit = current(); edit != nullptr && isLuauScript(edit->path())) {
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
    analyzer_->setProjectRoot(app::toPath(root));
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
    const bool luau = edit != nullptr && isLuauScript(edit->path());
    strictButton_->setEnabled(luau);
    if (!luau) {
        strictButton_->setChecked(false);
        return;
    }
    const QString firstLine = edit->document()->firstBlock().text().trimmed();
    strictButton_->setChecked(firstLine == QLatin1String("--!strict"));
}

void CodeEditorPanel::toggleStrictMode() {
    CodeEdit* edit = current();
    if (edit == nullptr || !isLuauScript(edit->path())) return;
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
    const std::string targetKey = lua_debug::keyOf(app::toPath(absolute));
    for (int i = 0; i < tabs_->count(); ++i) {
        auto* edit = qobject_cast<CodeEdit*>(tabs_->widget(i));
        if (edit != nullptr && lua_debug::keyOf(app::toPath(edit->path())) == targetKey) {
            tabs_->setCurrentIndex(i);
            if (line > 0) edit->goToLine(line);
            return edit;
        }
    }
    auto* edit = new CodeEdit(absolute);
    edit->setAnalyzer(analyzer_.get());
    const int index = tabs_->addTab(edit, QFileInfo(absolute).fileName());
    tabs_->setTabToolTip(index, absolute);
    tabs_->setCurrentIndex(index);
    connect(edit->document(), &QTextDocument::modificationChanged, this, [this, edit] { updateTabTitle(edit); });
    connect(edit, &QPlainTextEdit::textChanged, this, [this, edit] {
        if (edit == current() && isLuauScript(edit->path())) {
            updateStrictButton();
            liveCheckTimer_->start();
        }
    });
    connect(edit, &CodeEdit::breakpointsChanged, this, [](const QString& file, const std::set<int>& lines) {
        lua_debug::setBreakpoints(lua_debug::keyOf(app::toPath(file)), lines);
    });
    connect(edit, &CodeEdit::saved, this, [this, edit](const QString& file) {
        liveCheckTimer_->stop();
        if (isLuauScript(file)) {
            if (checkSyntax(edit)) {
                status_->setText(tr("Saved %1 — Luau OK (auto-reloads in Play mode)").arg(QFileInfo(file).fileName()));
            }
        } else {
            status_->setText(tr("Saved %1").arg(QFileInfo(file).fileName()));
        }
        emit fileSaved(file);
    });
    if (line > 0) edit->goToLine(line);
    updateStrictButton();
    if (isLuauScript(absolute)) checkSyntax(edit);
    return edit;
}

bool CodeEditorPanel::checkSyntax(CodeEdit* edit) {
    if (edit == nullptr) edit = current();
    diagnostics_->clear();
    errorCount_ = 0;
    warningCount_ = 0;
    if (edit == nullptr || !isLuauScript(edit->path())) {
        diagBadge_->hide();
        updateBottomPaneVisibility();
        return true;
    }
    const std::string code = edit->toPlainText().toStdString();
    const std::string fileName = QFileInfo(edit->path()).fileName().toStdString();
    const std::string fullPath = edit->path().toStdString();

    std::vector<LuauDiagnostic> diags = analyzer_->analyze(fullPath, code);

    // Also run the Luau bytecode compiler check so any compiler-only diagnostic is always surfaced.
    std::string compileErr;
    if (!LuaHost::checkSyntax(code, fileName, compileErr)) {
        const QString msg = QString::fromStdString(compileErr);
        static const QRegularExpression luaErr(QStringLiteral(R"(^(.+?):(\d+):\s*(.*)$)"));
        int line = 1;
        QString detail = msg;
        if (const auto m = luaErr.match(msg); m.hasMatch()) {
            line = m.captured(2).toInt();
            detail = m.captured(3);
        }
        const bool alreadyReported = std::any_of(diags.begin(), diags.end(), [&](const LuauDiagnostic& d) {
            return d.isError && d.line == line;
        });
        if (!alreadyReported) {
            diags.insert(diags.begin(), LuauDiagnostic{line, 1, line, 2, true, "SyntaxError", detail.toStdString()});
        }
    }

    edit->setDiagnostics(diags);

    const QString shortName = QFileInfo(edit->path()).fileName();
    for (const LuauDiagnostic& d : diags) {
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
        status_->setText(tr("Luau: %1 error(s) in %2 (line %3)")
                             .arg(errorCount_)
                             .arg(shortName)
                             .arg(diags.front().line));
    } else if (warningCount_ > 0) {
        diagBadge_->setText(tr("%1 warning(s)").arg(warningCount_));
        diagBadge_->setStyleSheet(QStringLiteral(
            "background: #2f2616; border: 1px solid #6b5320; border-radius: 4px; "
            "padding: 2px 8px; color: #f6d365; font-weight: 600; font-size: 8.5pt;"));
        status_->setText(tr("Luau: %1 warning(s) in %2").arg(warningCount_).arg(shortName));
    } else {
        diagBadge_->setText(tr("Luau OK"));
        diagBadge_->setStyleSheet(QStringLiteral(
            "background: #182b20; border: 1px solid #2b5a3a; border-radius: 4px; "
            "padding: 2px 8px; color: #7be0a0; font-weight: 600; font-size: 8.5pt;"));
    }

    updateBottomPaneVisibility();
    return errorCount_ == 0;
}

void CodeEditorPanel::setDebugPaused(const lua_debug::PauseState& state) {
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
    for (const lua_debug::LocalVar& v : state.locals) {
        new QTreeWidgetItem(localsGroup,
                            {QString::fromStdString(v.name), QString::fromStdString(v.value), QString::fromStdString(v.type)});
    }
    localsGroup->setExpanded(true);
    if (!state.selfFields.empty()) {
        auto* selfGroup = new QTreeWidgetItem(variables_, {tr("self"), {}, QStringLiteral("table")});
        for (const lua_debug::LocalVar& f : state.selfFields) {
            new QTreeWidgetItem(selfGroup,
                                {QString::fromStdString(f.name), QString::fromStdString(f.value), QString::fromStdString(f.type)});
        }
        selfGroup->setExpanded(true);
    }

    // Populate Call Stack.
    callStack_->clear();
    for (const lua_debug::StackFrame& frame : state.stack) {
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
    tabs_->setTabText(index, QFileInfo(edit->path()).fileName() + (edit->document()->isModified() ? QStringLiteral(" *") : QString()));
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
