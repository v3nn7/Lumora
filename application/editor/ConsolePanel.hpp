#pragma once

#include "common/ModuleExport.hpp"

#include "common/QtLogSink.hpp"

#include <QStringList>
#include <QWidget>

#include <functional>

class QComboBox;
class QLineEdit;
class QPlainTextEdit;
class QLabel;

namespace lumora::editor {

/// Live engine log with level filter, text search, and interactive LuaLum REPL bar (Play mode).
class LUMORA_EDITOR_API ConsolePanel final : public QWidget {
    Q_OBJECT
public:
    using CommandHandler = std::function<bool(const QString& code, QString& error)>;

    explicit ConsolePanel(app::LogBridge& bridge, QWidget* parent = nullptr);

    /// Installs the live LuaLum REPL callback (invoked when the user presses Enter in the command bar).
    void setCommandHandler(CommandHandler handler);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void append(const app::UiLogEntry& entry);
    void rebuild();
    [[nodiscard]] bool accepts(const app::UiLogEntry& entry) const;
    void updateCounts();
    void submitCommand();

    app::LogBridge& bridge_;
    CommandHandler commandHandler_;
    QPlainTextEdit* view_ = nullptr;
    QComboBox* level_ = nullptr;
    QLineEdit* search_ = nullptr;
    QLineEdit* repl_ = nullptr;
    QLabel* counts_ = nullptr;
    QStringList cmdHistory_;
    int cmdHistoryIndex_ = -1;
    int warnings_ = 0;
    int errors_ = 0;
};

} // namespace lumora::editor
