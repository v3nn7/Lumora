#pragma once

#include "common/ModuleExport.hpp"

#include "project/Project.hpp"

#include <QDialog>
#include <QImage>

#include <map>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace lumora::app {

class AppContext;

/// Template picker + name/location form. Template previews are real offscreen renders of
/// each template scene when the GPU is available.
class LUMORA_HUB_API NewProjectDialog final : public QDialog {
    Q_OBJECT
public:
    NewProjectDialog(AppContext& app, QWidget* parent = nullptr);

    /// Descriptor path of the created project (valid after exec() == Accepted).
    [[nodiscard]] const QString& createdDescriptor() const noexcept { return created_; }
    /// Selects the active template dimension filter (3D or 2D).
    void setDimensionFilter(ProjectDimension dimension);
    [[nodiscard]] ProjectDimension dimensionFilter() const noexcept { return dimension_; }

private:
    void populateTemplates();
    void updateState();
    void create();
    void renderPreviews();
    [[nodiscard]] ProjectTemplate selectedTemplate() const;
    [[nodiscard]] QString targetDirectory() const;

    AppContext& app_;
    ProjectDimension dimension_ = ProjectDimension::Mode3D;
    QPushButton* dim3dButton_ = nullptr;
    QPushButton* dim2dButton_ = nullptr;
    QListWidget* templates_ = nullptr;
    QLabel* templateDescription_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLineEdit* location_ = nullptr;
    QLabel* preview_ = nullptr;
    QLabel* error_ = nullptr;
    QPushButton* createButton_ = nullptr;
    QString created_;
    std::map<int, QImage> previews_;  // template id -> rendered preview (also used as thumbnail)
};

} // namespace lumora::app
