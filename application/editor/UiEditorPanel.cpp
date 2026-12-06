#include "editor/UiEditorPanel.hpp"

#include "common/ProjectUi.hpp"
#include "common/Theme.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <glm/common.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace lumora::editor {

namespace {

constexpr float kHandle = 8.0f;       // screen pixels of a resize handle
constexpr float kSnapPixels = 6.0f;   // screen-pixel threshold for smart guides
constexpr const char* kPaletteMime = "application/x-lumora-ui-widget-type";

QColor toColor(glm::vec4 c) {
    return QColor::fromRgbF(std::clamp(c.r, 0.0f, 1.0f), std::clamp(c.g, 0.0f, 1.0f), std::clamp(c.b, 0.0f, 1.0f),
                            std::clamp(c.a, 0.0f, 1.0f));
}

const char* typeLabel(UiWidget::Type t) {
    switch (t) {
        case UiWidget::Type::Panel: return "Panel";
        case UiWidget::Type::Label: return "Label";
        case UiWidget::Type::Button: return "Button";
        case UiWidget::Type::Checkbox: return "Checkbox";
        case UiWidget::Type::Slider: return "Slider";
        case UiWidget::Type::Image: return "Image";
    }
    return "Widget";
}

QColor typeAccent(UiWidget::Type t) {
    switch (t) {
        case UiWidget::Type::Panel: return QColor(0x63, 0xa4, 0xff);
        case UiWidget::Type::Label: return QColor(0xa6, 0xe3, 0xa1);
        case UiWidget::Type::Button: return QColor(0xf9, 0xb2, 0x4c);
        case UiWidget::Type::Checkbox: return QColor(0x94, 0xe2, 0xd5);
        case UiWidget::Type::Slider: return QColor(0xcb, 0xa6, 0xf7);
        case UiWidget::Type::Image: return QColor(0xf3, 0x8b, 0xa8);
    }
    return QColor(0x99, 0xa1, 0xb0);
}

QIcon widgetTypeIcon(UiWidget::Type t) {
    static std::map<UiWidget::Type, QIcon> cache;
    if (const auto it = cache.find(t); it != cache.end()) return it->second;
    QPixmap pm(16, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor c = typeAccent(t);
    p.setPen(QPen(c, 1.4));
    switch (t) {
        case UiWidget::Type::Panel:
            p.setBrush(QColor(c.red(), c.green(), c.blue(), 40));
            p.drawRoundedRect(QRectF(2, 2, 12, 12), 2.5, 2.5);
            break;
        case UiWidget::Type::Label: {
            QFont f = p.font();
            f.setBold(true);
            f.setPixelSize(12);
            p.setFont(f);
            p.drawText(QRect(0, 0, 16, 16), Qt::AlignCenter, QStringLiteral("T"));
            break;
        }
        case UiWidget::Type::Button:
            p.setBrush(QColor(c.red(), c.green(), c.blue(), 65));
            p.drawRoundedRect(QRectF(1.5, 4, 13, 8), 3, 3);
            break;
        case UiWidget::Type::Checkbox:
            p.drawRoundedRect(QRectF(2.5, 2.5, 11, 11), 2, 2);
            p.drawLine(QPointF(5, 8.2), QPointF(7.2, 10.5));
            p.drawLine(QPointF(7.2, 10.5), QPointF(11.2, 5.5));
            break;
        case UiWidget::Type::Slider:
            p.drawLine(QPointF(2, 8), QPointF(14, 8));
            p.setBrush(c);
            p.drawEllipse(QPointF(9.5, 8), 3, 3);
            break;
        case UiWidget::Type::Image:
            p.drawRoundedRect(QRectF(2, 2.5, 12, 11), 2, 2);
            p.drawLine(QPointF(3.5, 11.5), QPointF(6.5, 8));
            p.drawLine(QPointF(6.5, 8), QPointF(9, 10.5));
            p.drawLine(QPointF(9, 10.5), QPointF(11.5, 6.5));
            p.drawLine(QPointF(11.5, 6.5), QPointF(13, 11.5));
            break;
    }
    return cache[t] = QIcon(pm);
}

struct AnchorPreset {
    const char* label;
    glm::vec2 min, max;
};
constexpr AnchorPreset kPresets[] = {
    {"Top Left", {0, 0}, {0, 0}},       {"Top", {0.5f, 0}, {0.5f, 0}},       {"Top Right", {1, 0}, {1, 0}},
    {"Left", {0, 0.5f}, {0, 0.5f}},     {"Center", {0.5f, 0.5f}, {0.5f, 0.5f}}, {"Right", {1, 0.5f}, {1, 0.5f}},
    {"Bottom Left", {0, 1}, {0, 1}},    {"Bottom", {0.5f, 1}, {0.5f, 1}},    {"Bottom Right", {1, 1}, {1, 1}},
    {"Stretch Top", {0, 0}, {1, 0}},    {"Stretch Bottom", {0, 1}, {1, 1}},  {"Stretch Left", {0, 0}, {0, 1}},
    {"Stretch Right", {1, 0}, {1, 1}},  {"Stretch", {0, 0}, {1, 1}},
};

QString parentPath(const QString& path) {
    const int slash = path.lastIndexOf(QLatin1Char('/'));
    return slash < 0 ? QString() : path.left(slash);
}

int indexOf(const QString& path) { return path.mid(path.lastIndexOf(QLatin1Char('/')) + 1).toInt(); }

QString childPath(const QString& parent, int index) {
    return parent.isEmpty() ? QString::number(index) : parent + QLatin1Char('/') + QString::number(index);
}

bool isDescendantOrSame(const QString& candidate, const QString& ancestor) {
    if (ancestor.isEmpty()) return true;
    return candidate == ancestor || candidate.startsWith(ancestor + QLatin1Char('/'));
}

QDoubleSpinBox* makeCompactSpin(float min = -1.0e5f, float max = 1.0e5f, float step = 1.0f, int decimals = 1) {
    auto* spin = new QDoubleSpinBox;
    spin->setRange(min, max);
    spin->setSingleStep(step);
    spin->setDecimals(decimals);
    spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    spin->setKeyboardTracking(false);
    spin->setAccelerated(true);
    spin->setMinimumWidth(46);
    spin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return spin;
}

bool widgetHasFocus(const QWidget* w) { return w->hasFocus() || w->isAncestorOf(QApplication::focusWidget()); }

QFormLayout* makeCardForm(QWidget* body) {
    auto* form = new QFormLayout(body);
    form->setContentsMargins(8, 8, 4, 4);
    form->setHorizontalSpacing(8);
    form->setVerticalSpacing(5);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    return form;
}

QLabel* mutedLabel(const QString& text) {
    auto* l = new QLabel(text);
    l->setProperty("muted", true);
    return l;
}

/// Draggable palette button: click to add immediately, or drag onto the canvas.
class PaletteButton final : public QToolButton {
public:
    PaletteButton(UiWidget::Type type, QWidget* parent = nullptr) : QToolButton(parent), type_(type) {
        setIcon(widgetTypeIcon(type));
        setIconSize(QSize(16, 16));
        setText(QString::fromLatin1(typeLabel(type)));
        setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(28);
        setCursor(Qt::OpenHandCursor);
        setToolTip(tr("Click to add %1, or drag onto the canvas").arg(QString::fromLatin1(typeLabel(type))));
        setStyleSheet(QStringLiteral(
            "QToolButton { background: #20242c; border: 1px solid #2e333d; border-radius: 5px;"
            "  padding: 2px 6px; color: #dfe3eb; text-align: left; }"
            "QToolButton:hover { background: #292f3a; border-color: #4b5568; }"
            "QToolButton:pressed { background: #1a1e25; }"));
    }

protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) pressPos_ = e->position().toPoint();
        QToolButton::mousePressEvent(e);
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        if (!(e->buttons() & Qt::LeftButton)) return;
        if ((e->position().toPoint() - pressPos_).manhattanLength() < QApplication::startDragDistance()) return;
        setDown(false);
        auto* drag = new QDrag(this);
        auto* mime = new QMimeData;
        mime->setData(QString::fromLatin1(kPaletteMime), QByteArray::number(static_cast<int>(type_)));
        drag->setMimeData(mime);
        drag->setPixmap(icon().pixmap(24, 24));
        drag->exec(Qt::CopyAction);
    }

private:
    UiWidget::Type type_;
    QPoint pressPos_;
};

/// Mini visual tile representing an anchor preset (e.g. Top-Left, Center, Stretch).
QIcon anchorPresetIcon(glm::vec2 min, glm::vec2 max) {
    QPixmap pm(22, 22);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF box(2.5, 2.5, 17, 17);
    p.setPen(QPen(QColor(0x52, 0x5b, 0x6b), 1.2));
    p.setBrush(QColor(0x1b, 0x1e, 0x25));
    p.drawRoundedRect(box, 2, 2);
    const bool stretchX = min.x != max.x;
    const bool stretchY = min.y != max.y;
    const qreal x0 = box.left() + 2.5 + min.x * (box.width() - 5.0);
    const qreal y0 = box.top() + 2.5 + min.y * (box.height() - 5.0);
    const qreal x1 = box.left() + 2.5 + max.x * (box.width() - 5.0);
    const qreal y1 = box.top() + 2.5 + max.y * (box.height() - 5.0);
    const QColor accent(0x59, 0xa8, 0xff);
    p.setPen(QPen(accent, 1.6));
    p.setBrush(QColor(accent.red(), accent.green(), accent.blue(), 120));
    if (stretchX || stretchY) {
        QRectF r(x0, y0, std::max(x1 - x0, 4.0), std::max(y1 - y0, 4.0));
        if (!stretchX) r.moveLeft(x0 - 2.0);
        if (!stretchY) r.moveTop(y0 - 2.0);
        p.drawRect(r);
    } else {
        p.drawRect(QRectF(x0 - 2.2, y0 - 2.2, 4.4, 4.4));
    }
    return QIcon(pm);
}

enum class Handle { None, Move, TL, T, TR, R, BR, B, BL, L };

Qt::CursorShape cursorFor(Handle h) {
    switch (h) {
        case Handle::TL:
        case Handle::BR: return Qt::SizeFDiagCursor;
        case Handle::TR:
        case Handle::BL: return Qt::SizeBDiagCursor;
        case Handle::L:
        case Handle::R: return Qt::SizeHorCursor;
        case Handle::T:
        case Handle::B: return Qt::SizeVerCursor;
        case Handle::Move: return Qt::SizeAllCursor;
        case Handle::None: return Qt::ArrowCursor;
    }
    return Qt::ArrowCursor;
}

struct SnapGuide {
    bool vertical = true;
    float pos = 0.0f;    // document x (vertical) or y (horizontal)
    float start = 0.0f;  // span start along the other axis
    float end = 0.0f;    // span end along the other axis
};

} // namespace

// ---- Canvas -------------------------------------------------------------------------------------

class UiCanvas final : public QWidget {
public:
    explicit UiCanvas(UiEditorPanel& panel) : panel_(panel) {
        setMinimumSize(140, 120);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setAcceptDrops(true);
    }

    void setZoom(float zoom) {
        if (zoom <= 0.0f) {
            autoFit_ = true;
            pan_ = QPointF(0.0, 0.0);
        } else {
            autoFit_ = false;
            zoom_ = std::clamp(zoom, 0.15f, 5.0f);
        }
        update();
    }

    [[nodiscard]] float effectiveScale() const {
        const glm::vec2 res = panel_.resolution();
        const float fit = std::min((static_cast<float>(width()) - 48.0f) / res.x,
                                   (static_cast<float>(height()) - 48.0f) / res.y);
        return std::max(autoFit_ ? fit : zoom_, 0.05f);
    }

    [[nodiscard]] bool isAutoFit() const noexcept { return autoFit_; }

    /// Document pixels to widget pixels: scale and origin.
    [[nodiscard]] std::pair<float, QPointF> transform() const {
        const glm::vec2 res = panel_.resolution();
        const float scale = effectiveScale();
        const QPointF origin((width() - res.x * scale) * 0.5 + pan_.x(),
                             (height() - res.y * scale) * 0.5 + pan_.y());
        return {scale, origin};
    }

    [[nodiscard]] glm::vec2 toDoc(QPointF pt) const {
        const auto [scale, origin] = transform();
        return {static_cast<float>((pt.x() - origin.x()) / scale), static_cast<float>((pt.y() - origin.y()) / scale)};
    }

    void resetPreview() {
        previewDoc_ = panel_.document();
        previewScroll_.clear();
        previewToast_.clear();
        previewHovered_.clear();
        previewActive_.clear();
        update();
    }

    void draw(QPainter& p) {
        p.setRenderHint(QPainter::Antialiasing);
        // Studio backdrop with subtle dot texture.
        p.fillRect(rect(), QColor(0x16, 0x18, 0x1d));
        const auto [scale, origin] = transform();
        const glm::vec2 res = panel_.resolution();
        auto toWidget = [&](glm::vec4 r) {
            return QRectF(origin.x() + r.x * scale, origin.y() + r.y * scale, r.z * scale, r.w * scale);
        };

        // Screen drop shadow & backdrop.
        const QRectF screen(origin, QSizeF(res.x * scale, res.y * scale));
        p.fillRect(screen.translated(4, 6), QColor(0, 0, 0, 90));
        p.fillRect(screen, QColor(0x28, 0x32, 0x40));

        // Optional grid overlay inside the screen.
        if (panel_.showGrid() && !panel_.previewMode()) {
            const float step = std::max(panel_.gridSize(), 2.0f);
            if (step * scale >= 6.0f) {
                const QPen minorPen(QColor(255, 255, 255, 16), 1.0);
                const QPen majorPen(QColor(255, 255, 255, 34), 1.0);
                const int cols = static_cast<int>(std::ceil(res.x / step));
                const int rows = static_cast<int>(std::ceil(res.y / step));
                for (int x = 1; x < cols; ++x) {
                    p.setPen(x % 4 == 0 ? majorPen : minorPen);
                    const qreal wx = origin.x() + x * step * scale;
                    p.drawLine(QPointF(wx, screen.top()), QPointF(wx, screen.bottom()));
                }
                for (int y = 1; y < rows; ++y) {
                    p.setPen(y % 4 == 0 ? majorPen : minorPen);
                    const qreal wy = origin.y() + y * step * scale;
                    p.drawLine(QPointF(screen.left(), wy), QPointF(screen.right(), wy));
                }
            }
        }

        // Resolution & mode header above the screen frame.
        {
            QFont f = p.font();
            f.setPixelSize(11);
            p.setFont(f);
            p.setPen(panel_.previewMode() ? QColor(0x6c, 0xd8, 0x9b) : QColor(0x8c, 0x95, 0xa6));
            const QString tag = panel_.previewMode()
                                    ? QStringLiteral("PREVIEW  ·  %1 × %2  (interactive)")
                                          .arg(static_cast<int>(res.x))
                                          .arg(static_cast<int>(res.y))
                                    : QStringLiteral("%1 × %2  ·  %3%")
                                          .arg(static_cast<int>(res.x))
                                          .arg(static_cast<int>(res.y))
                                          .arg(static_cast<int>(std::lround(scale * 100.0f)));
            p.drawText(QPointF(screen.left() + 2, screen.top() - 7), tag);
        }

        p.setPen(QPen(panel_.previewMode() ? QColor(0x4b, 0xb8, 0x7a) : QColor(0x4e, 0x59, 0x6b), 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(screen);

        const UiDocument& activeDoc = panel_.previewMode() ? previewDoc_ : panel_.document();
        std::map<std::string, float> contentHeights;
        const std::vector<UiPlaced> placed =
            layoutUi(activeDoc, res, panel_.previewMode() ? previewScroll_ : std::map<std::string, float>{}, &contentHeights);

        QRectF selectedRect;
        bool hasSelectedRect = false;
        glm::vec4 selectedDocRect{0.0f};
        QRectF hoverRect;
        QString hoverName;

        for (const UiPlaced& item : placed) {
            const UiWidget& w = *item.widget;
            const QRectF r = toWidget(item.rect);
            const QString qpath = QString::fromStdString(item.path);
            const bool isHoveredPreview = panel_.previewMode() && qpath == previewHovered_;
            const bool isActivePreview = panel_.previewMode() && qpath == previewActive_;

            p.save();
            if (item.clip.x > -1.0e8f) {
                p.setClipRect(toWidget({item.clip.x, item.clip.y, item.clip.z - item.clip.x, item.clip.w - item.clip.y}));
            }
            QFont font = p.font();
            font.setPixelSize(std::max(1, static_cast<int>(w.fontSize * scale)));
            p.setFont(font);
            const QString text = QString::fromStdString(w.text);
            switch (w.type) {
                case UiWidget::Type::Panel:
                    if (w.color.a > 0.0f) p.fillRect(r, toColor(w.color));
                    if (!panel_.previewMode()) {
                        p.setPen(QPen(QColor(255, 255, 255, 42), 1, Qt::DashLine));
                        p.setBrush(Qt::NoBrush);
                        p.drawRect(r);
                    }
                    if (w.scroll) {
                        const float ch = contentHeights[item.path];
                        const float vh = std::max(item.rect.w - w.padding.y - w.padding.w, 1.0f);
                        if (ch > vh) {
                            const float offset = panel_.previewMode() ? previewScroll_[item.path] : 0.0f;
                            const float bar = std::max(vh * vh / ch, 16.0f);
                            const float at = (vh - bar) * (offset / std::max(ch - vh, 1.0f));
                            p.fillRect(toWidget({item.rect.x + item.rect.z - 5.0f, item.rect.y + w.padding.y + at, 3.0f, bar}),
                                       QColor(255, 255, 255, 95));
                        }
                    }
                    break;
                case UiWidget::Type::Label: {
                    p.setPen(toColor(w.color));
                    const Qt::Alignment align = w.align == 1 ? Qt::AlignHCenter : w.align == 2 ? Qt::AlignRight : Qt::AlignLeft;
                    p.drawText(r, align | Qt::AlignVCenter, text);
                    break;
                }
                case UiWidget::Type::Button: {
                    QColor bg = isActivePreview    ? QColor(64, 114, 198, 245)
                                : isHoveredPreview ? QColor(59, 64, 79, 242)
                                                   : QColor::fromRgbF(0.16f, 0.17f, 0.21f, 0.92f);
                    p.fillRect(r, bg);
                    if (isHoveredPreview || isActivePreview) {
                        p.fillRect(QRectF(r.left(), r.bottom() - std::max(2.0, 3.0 * scale), r.width(), std::max(2.0, 3.0 * scale)),
                                   QColor(84, 143, 242));
                    }
                    p.setPen(QColor(242, 245, 250));
                    p.drawText(r, Qt::AlignCenter, text);
                    break;
                }
                case UiWidget::Type::Checkbox: {
                    const qreal box = std::min(r.height() - 6.0 * scale, 26.0 * scale);
                    const QRectF b(r.left() + 4.0 * scale, r.center().y() - box / 2, box, box);
                    p.fillRect(b, isHoveredPreview ? QColor(59, 64, 79, 242) : QColor::fromRgbF(0.16f, 0.17f, 0.21f, 0.92f));
                    if (w.value != 0.0f) p.fillRect(b.adjusted(5 * scale, 5 * scale, -5 * scale, -5 * scale), QColor(84, 143, 242));
                    p.setPen(QColor(242, 245, 250));
                    p.drawText(r.adjusted(box + 8 * scale, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
                    break;
                }
                case UiWidget::Type::Slider: {
                    p.fillRect(r, isHoveredPreview ? QColor(42, 46, 56, 245) : QColor::fromRgbF(0.11f, 0.12f, 0.15f, 0.95f));
                    const float t = w.max > w.min ? std::clamp((w.value - w.min) / (w.max - w.min), 0.0f, 1.0f) : 0.0f;
                    p.fillRect(QRectF(r.left(), r.top(), r.width() * t, r.height()),
                               isActivePreview ? QColor(84, 143, 242, 245) : QColor(63, 107, 181, 235));
                    p.setPen(QColor(242, 245, 250));
                    p.drawText(r.adjusted(10 * scale, 0, -10 * scale, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
                    p.drawText(r.adjusted(10 * scale, 0, -10 * scale, 0), Qt::AlignRight | Qt::AlignVCenter,
                               QString::number(w.value, 'f', 2));
                    break;
                }
                case UiWidget::Type::Image: {
                    const QImage picture = panel_.image(w.image);
                    if (!picture.isNull()) {
                        p.drawImage(r, picture);
                    } else {
                        p.fillRect(r, QColor(255, 255, 255, 28));
                        p.setPen(QPen(QColor(255, 255, 255, 70), 1, Qt::DashLine));
                        p.drawRect(r);
                        p.drawLine(r.topLeft(), r.bottomRight());
                        p.drawLine(r.topRight(), r.bottomLeft());
                        p.setPen(QColor(255, 255, 255, 160));
                        p.drawText(r, Qt::AlignCenter, QStringLiteral("Image"));
                    }
                    break;
                }
            }
            p.restore();

            if (!panel_.previewMode()) {
                if (qpath == panel_.selected()) {
                    selectedRect = r;
                    selectedDocRect = item.rect;
                    hasSelectedRect = true;
                } else if (qpath == hoveredPath_ && !qpath.isEmpty()) {
                    hoverRect = r;
                    hoverName = QString::fromStdString(w.name);
                }
            }
        }

        if (!panel_.previewMode()) {
            // Hover outline.
            if (!hoverRect.isNull()) {
                p.setPen(QPen(QColor(96, 175, 255, 190), 1.4, Qt::DashLine));
                p.setBrush(Qt::NoBrush);
                p.drawRect(hoverRect);
                QFont f = p.font();
                f.setPixelSize(10);
                p.setFont(f);
                const QRectF tag(hoverRect.left(), hoverRect.top() - 16,
                                 p.fontMetrics().horizontalAdvance(hoverName) + 10, 15);
                p.fillRect(tag, QColor(36, 98, 170, 220));
                p.setPen(Qt::white);
                p.drawText(tag, Qt::AlignCenter, hoverName);
            }

            // Visual anchor pins for the selected anchored widget.
            const UiWidget* selW = panel_.widgetAt(panel_.selected());
            const UiWidget* selParent = panel_.selected().isEmpty() ? nullptr : panel_.widgetAt(parentPath(panel_.selected()));
            if (hasSelectedRect && selW != nullptr && selParent != nullptr && selParent->layout == UiWidget::Layout::None) {
                const glm::vec4 pc = panel_.parentContentRect(panel_.selected());
                const QPointF aMin(origin.x() + (pc.x + selW->anchorMin.x * pc.z) * scale,
                                   origin.y() + (pc.y + selW->anchorMin.y * pc.w) * scale);
                const QPointF aMax(origin.x() + (pc.x + selW->anchorMax.x * pc.z) * scale,
                                   origin.y() + (pc.y + selW->anchorMax.y * pc.w) * scale);
                // Dashed offset guide lines from anchor box to selection rect.
                p.setPen(QPen(QColor(86, 204, 242, 130), 1.0, Qt::DotLine));
                p.drawLine(aMin, selectedRect.topLeft());
                p.drawLine(aMax, selectedRect.bottomRight());
                if (aMin != aMax) {
                    p.setPen(QPen(QColor(86, 204, 242, 110), 1.0, Qt::DashLine));
                    p.setBrush(Qt::NoBrush);
                    p.drawRect(QRectF(aMin, aMax));
                }
                // Little cyan diamonds at the anchor points.
                auto drawPin = [&](QPointF pt) {
                    QPainterPath diamond;
                    diamond.moveTo(pt + QPointF(0, -5));
                    diamond.lineTo(pt + QPointF(5, 0));
                    diamond.lineTo(pt + QPointF(0, 5));
                    diamond.lineTo(pt + QPointF(-5, 0));
                    diamond.closeSubpath();
                    p.setPen(QPen(QColor(15, 25, 35), 1.0));
                    p.setBrush(QColor(86, 204, 242));
                    p.drawPath(diamond);
                };
                drawPin(aMin);
                if (aMax != aMin) drawPin(aMax);
            }

            // Smart alignment guides while dragging/resizing.
            if (!guides_.empty()) {
                p.setPen(QPen(QColor(255, 72, 168, 220), 1.2));
                for (const SnapGuide& g : guides_) {
                    if (g.vertical) {
                        const qreal x = origin.x() + g.pos * scale;
                        p.drawLine(QPointF(x, origin.y() + g.start * scale), QPointF(x, origin.y() + g.end * scale));
                    } else {
                        const qreal y = origin.y() + g.pos * scale;
                        p.drawLine(QPointF(origin.x() + g.start * scale, y), QPointF(origin.x() + g.end * scale, y));
                    }
                }
            }

            // Selection box + 8 resize handles + dimensions pill.
            if (hasSelectedRect) {
                p.setPen(QPen(QColor(255, 170, 40), 1.8));
                p.setBrush(Qt::NoBrush);
                p.drawRect(selectedRect);
                if (!panel_.selected().isEmpty()) {
                    const auto handles = handlePoints(selectedRect);
                    p.setPen(QPen(QColor(255, 150, 20), 1.5));
                    p.setBrush(QColor(255, 252, 245));
                    for (const auto& [h, pt] : handles) {
                        p.drawRect(QRectF(pt.x() - kHandle / 2.0, pt.y() - kHandle / 2.0, kHandle, kHandle));
                    }
                    // Dimensions pill below selection.
                    const QString dims = QStringLiteral("%1 × %2")
                                             .arg(static_cast<int>(std::lround(selectedDocRect.z)))
                                             .arg(static_cast<int>(std::lround(selectedDocRect.w)));
                    QFont f = p.font();
                    f.setPixelSize(10);
                    f.setBold(true);
                    p.setFont(f);
                    const qreal tw = p.fontMetrics().horizontalAdvance(dims) + 12;
                    const QRectF pill(selectedRect.center().x() - tw * 0.5, selectedRect.bottom() + 7, tw, 16);
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(255, 156, 30, 230));
                    p.drawRoundedRect(pill, 4, 4);
                    p.setPen(QColor(20, 18, 15));
                    p.drawText(pill, Qt::AlignCenter, dims);
                }
            }

            // Drop indicator when dragging a widget from the Palette.
            if (dropPreviewActive_) {
                p.setPen(QPen(QColor(95, 210, 140), 1.8, Qt::DashLine));
                p.setBrush(QColor(95, 210, 140, 35));
                p.drawRoundedRect(QRectF(dropPreviewPos_.x() - 40, dropPreviewPos_.y() - 18, 80, 36), 4, 4);
            }
        } else if (!previewToast_.isEmpty()) {
            // Interactive preview click feedback pill.
            QFont f = p.font();
            f.setPixelSize(12);
            f.setBold(true);
            p.setFont(f);
            const qreal tw = p.fontMetrics().horizontalAdvance(previewToast_) + 20;
            const QRectF toast(screen.center().x() - tw * 0.5, screen.bottom() + 10, tw, 24);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(46, 150, 92, 230));
            p.drawRoundedRect(toast, 6, 6);
            p.setPen(Qt::white);
            p.drawText(toast, Qt::AlignCenter, previewToast_);
        }

        // Live Collab 2.5 remote cursors
        const auto& cursors = panel_.remoteCursors();
        if (!cursors.empty()) {
            QFont cf = p.font();
            cf.setPointSizeF(8.5);
            cf.setBold(true);
            p.setFont(cf);
            const QFontMetrics fm(cf);
            for (const RemoteUiCursor& rc : cursors) {
                const QPointF tip(origin.x() + rc.pos.x() * scale, origin.y() + rc.pos.y() * scale);
                const QColor c = rc.color.isValid() ? rc.color : QColor(QStringLiteral("#4fb3ff"));
                const QPolygonF arrow({tip, tip + QPointF(0, 14), tip + QPointF(4, 10), tip + QPointF(10, 10)});
                p.setPen(QPen(QColor(0x10, 0x12, 0x16), 1.5));
                p.setBrush(c);
                p.drawPolygon(arrow);
                const QRectF pill(tip.x() + 10.0, tip.y() + 10.0, fm.horizontalAdvance(rc.name) + 10.0, fm.height() + 4.0);
                p.setPen(Qt::NoPen);
                p.drawRoundedRect(pill, 4.0, 4.0);
                p.setPen(QColor(0x0b, 0x0d, 0x10));
                p.drawText(pill, Qt::AlignCenter, rc.name);
            }
        }
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        draw(p);
    }

    void wheelEvent(QWheelEvent* e) override {
        const float steps = static_cast<float>(e->angleDelta().y()) / 120.0f;
        if (steps == 0.0f) return;
        if (panel_.previewMode()) {
            // Scroll the topmost scrollable panel under the cursor.
            const glm::vec2 doc = toDoc(e->position());
            std::map<std::string, float> heights;
            const auto placed = layoutUi(previewDoc_, panel_.resolution(), previewScroll_, &heights);
            for (auto it = placed.rbegin(); it != placed.rend(); ++it) {
                if (it->widget->type != UiWidget::Type::Panel || !it->widget->scroll) continue;
                const glm::vec4 r = it->rect;
                if (doc.x >= r.x && doc.y >= r.y && doc.x < r.x + r.z && doc.y < r.y + r.w) {
                    const float view = std::max(r.w - it->widget->padding.y - it->widget->padding.w, 1.0f);
                    float& off = previewScroll_[it->path];
                    off = std::clamp(off - steps * 40.0f, 0.0f, std::max(heights[it->path] - view, 0.0f));
                    update();
                    e->accept();
                    return;
                }
            }
            return;
        }
        // Zoom around mouse cursor!
        const float oldScale = effectiveScale();
        const glm::vec2 docBefore = toDoc(e->position());
        autoFit_ = false;
        zoom_ = std::clamp(oldScale * std::pow(1.15f, steps), 0.15f, 5.0f);
        const auto [newScale, newOrigin] = transform();
        const QPointF screenAfter(newOrigin.x() + docBefore.x * newScale, newOrigin.y() + docBefore.y * newScale);
        pan_ += (e->position() - screenAfter);
        panel_.updateToolbarState();
        update();
        e->accept();
    }

    void mousePressEvent(QMouseEvent* e) override {
        closeInlineEditor(true);
        setFocus();
        if (e->button() == Qt::MiddleButton || (e->button() == Qt::LeftButton && spaceHeld_)) {
            panning_ = true;
            last_ = e->position();
            setCursor(Qt::ClosedHandCursor);
            return;
        }
        if (panel_.previewMode()) {
            if (e->button() == Qt::LeftButton) handlePreviewPress(toDoc(e->position()));
            return;
        }
        if (e->button() == Qt::RightButton) {
            showCanvasContextMenu(e->position());
            return;
        }
        if (e->button() != Qt::LeftButton) return;

        const QPointF at = e->position();
        last_ = at;
        pressDoc_ = toDoc(at);
        handle_ = hitHandle(at);
        guides_.clear();
        if (handle_ == Handle::None) {
            const QString hit = hitWidget(at);
            panel_.select(hit);
            if (!hit.isEmpty()) handle_ = Handle::Move;
        }
        if (handle_ != Handle::None) {
            if (const UiWidget* w = panel_.widgetAt(panel_.selected())) {
                dragStartOffsetMin_ = w->offsetMin;
                dragStartOffsetMax_ = w->offsetMax;
                dragStartSize_ = w->size;
                dragStartRect_ = panel_.widgetRect(panel_.selected());
            }
        }
        moved_ = false;
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        if (!panel_.file().isEmpty() && (!cursorThrottle_.isValid() || cursorThrottle_.elapsed() >= 50)) {
            cursorThrottle_.restart();
            const glm::vec2 doc = toDoc(e->position());
            QString rel = QDir(panel_.root_).relativeFilePath(panel_.file());
            rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
            if (!rel.startsWith(QLatin1String(".."))) {
                emit panel_.localCursorMoved(rel, qRound(doc.x), qRound(doc.y));
            }
        }
        if (panning_) {
            pan_ += (e->position() - last_);
            last_ = e->position();
            update();
            return;
        }
        if (panel_.previewMode()) {
            handlePreviewMove(toDoc(e->position()), (e->buttons() & Qt::LeftButton) != 0);
            return;
        }
        if (handle_ == Handle::None || !(e->buttons() & Qt::LeftButton)) {
            const Handle h = hitHandle(e->position());
            if (h != Handle::None) {
                setCursor(cursorFor(h));
            } else {
                const QString hit = hitWidget(e->position());
                if (hit != hoveredPath_) {
                    hoveredPath_ = hit;
                    update();
                }
                setCursor(spaceHeld_ ? Qt::OpenHandCursor : (!hit.isEmpty() ? Qt::ArrowCursor : Qt::ArrowCursor));
            }
            return;
        }

        const glm::vec2 curDoc = toDoc(e->position());
        glm::vec2 totalDelta = curDoc - pressDoc_;
        const bool snap = panel_.snapToGrid() && !(e->modifiers() & Qt::AltModifier);
        const QString sel = panel_.selected();
        UiWidget* w = panel_.widgetAt(sel);
        const UiWidget* parent = panel_.widgetAt(parentPath(sel));
        if (w == nullptr || parent == nullptr || sel.isEmpty()) return;

        guides_.clear();
        if (parent->layout == UiWidget::Layout::None) {
            if (handle_ == Handle::Move) {
                glm::vec4 target = dragStartRect_ + glm::vec4(totalDelta.x, totalDelta.y, 0.0f, 0.0f);
                if (snap) {
                    const glm::vec2 snapped = snapMove(sel, target);
                    totalDelta += snapped;
                }
                w->offsetMin = dragStartOffsetMin_ + totalDelta;
                w->offsetMax = dragStartOffsetMax_ + totalDelta;
            } else {
                glm::vec4 edge{0.0f};  // left, top, right, bottom
                if (handle_ == Handle::L || handle_ == Handle::TL || handle_ == Handle::BL) edge.x = totalDelta.x;
                if (handle_ == Handle::T || handle_ == Handle::TL || handle_ == Handle::TR) edge.y = totalDelta.y;
                if (handle_ == Handle::R || handle_ == Handle::TR || handle_ == Handle::BR) edge.z = totalDelta.x;
                if (handle_ == Handle::B || handle_ == Handle::BL || handle_ == Handle::BR) edge.w = totalDelta.y;
                if (snap) edge = snapResize(sel, dragStartRect_, edge);
                // Prevent inverting below 8px minimum size.
                const float minW = 8.0f, minH = 8.0f;
                glm::vec2 newMin = dragStartOffsetMin_ + glm::vec2(edge.x, edge.y);
                glm::vec2 newMax = dragStartOffsetMax_ + glm::vec2(edge.z, edge.w);
                const float curW = dragStartRect_.z + edge.z - edge.x;
                const float curH = dragStartRect_.w + edge.w - edge.y;
                if (curW < minW) {
                    if (edge.x != 0.0f) newMin.x -= (minW - curW);
                    else newMax.x += (minW - curW);
                }
                if (curH < minH) {
                    if (edge.y != 0.0f) newMin.y -= (minH - curH);
                    else newMax.y += (minH - curH);
                }
                w->offsetMin = newMin;
                w->offsetMax = newMax;
            }
        } else if (handle_ != Handle::Move) {
            // Stack / grid child: resize its size field.
            float dx = (handle_ == Handle::R || handle_ == Handle::TR || handle_ == Handle::BR) ? totalDelta.x : 0.0f;
            float dy = (handle_ == Handle::B || handle_ == Handle::BL || handle_ == Handle::BR) ? totalDelta.y : 0.0f;
            if (snap) {
                const float g = std::max(panel_.gridSize(), 1.0f);
                if (dx != 0.0f) dx = std::round((dragStartSize_.x + dx) / g) * g - dragStartSize_.x;
                if (dy != 0.0f) dy = std::round((dragStartSize_.y + dy) / g) * g - dragStartSize_.y;
            }
            if (parent->layout == UiWidget::Layout::Horizontal && dx != 0.0f) {
                w->size.x = std::max(dragStartSize_.x + dx, 8.0f);
            }
            if (dy != 0.0f) w->size.y = std::max(dragStartSize_.y + dy, 8.0f);
        }

        moved_ = true;
        update();
        for (const Refresher& r : panel_.refreshers_) r();
    }

    void mouseReleaseEvent(QMouseEvent*) override {
        if (panning_) {
            panning_ = false;
            setCursor(spaceHeld_ ? Qt::OpenHandCursor : Qt::ArrowCursor);
            return;
        }
        if (panel_.previewMode()) {
            if (!previewActive_.isEmpty()) {
                handlePreviewRelease(previewActive_);
                previewActive_.clear();
                update();
            }
            return;
        }
        guides_.clear();
        if (moved_) panel_.changed();  // the whole drag is one undo step
        handle_ = Handle::None;
        moved_ = false;
        update();
    }

    void mouseDoubleClickEvent(QMouseEvent* e) override {
        if (panel_.previewMode() || e->button() != Qt::LeftButton) return;
        const QString hit = hitWidget(e->position());
        if (hit.isEmpty()) return;
        panel_.select(hit);
        UiWidget* w = panel_.widgetAt(hit);
        if (w == nullptr || w->type == UiWidget::Type::Panel || w->type == UiWidget::Type::Image) return;
        startInlineEdit(hit, *w);
    }

    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_Space && !e->isAutoRepeat()) {
            spaceHeld_ = true;
            if (!panning_) setCursor(Qt::OpenHandCursor);
            return;
        }
        if (panel_.previewMode() || panel_.selected().isEmpty()) {
            QWidget::keyPressEvent(e);
            return;
        }
        const float step = (e->modifiers() & Qt::ShiftModifier) ? 10.0f : 1.0f;
        switch (e->key()) {
            case Qt::Key_Left: panel_.moveWidget(panel_.selected(), {-step, 0.0f}); return;
            case Qt::Key_Right: panel_.moveWidget(panel_.selected(), {step, 0.0f}); return;
            case Qt::Key_Up: panel_.moveWidget(panel_.selected(), {0.0f, -step}); return;
            case Qt::Key_Down: panel_.moveWidget(panel_.selected(), {0.0f, step}); return;
            default: break;
        }
        QWidget::keyPressEvent(e);
    }

    void keyReleaseEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_Space && !e->isAutoRepeat()) {
            spaceHeld_ = false;
            if (!panning_) setCursor(Qt::ArrowCursor);
            return;
        }
        QWidget::keyReleaseEvent(e);
    }

    void dragEnterEvent(QDragEnterEvent* e) override {
        if (!panel_.previewMode() && e->mimeData()->hasFormat(QString::fromLatin1(kPaletteMime))) {
            dropPreviewActive_ = true;
            dropPreviewPos_ = e->position();
            update();
            e->acceptProposedAction();
        }
    }

    void dragMoveEvent(QDragMoveEvent* e) override {
        if (dropPreviewActive_) {
            dropPreviewPos_ = e->position();
            update();
            e->acceptProposedAction();
        }
    }

    void dragLeaveEvent(QDragLeaveEvent*) override {
        dropPreviewActive_ = false;
        update();
    }

    void dropEvent(QDropEvent* e) override {
        dropPreviewActive_ = false;
        update();
        if (panel_.previewMode() || !e->mimeData()->hasFormat(QString::fromLatin1(kPaletteMime))) return;
        const auto type = static_cast<UiWidget::Type>(e->mimeData()->data(QString::fromLatin1(kPaletteMime)).toInt());
        const QString target = panel_.panelFor(hitWidget(e->position()));
        glm::vec2 docPos = toDoc(e->position());
        if (panel_.snapToGrid()) {
            const float g = std::max(panel_.gridSize(), 1.0f);
            docPos = {std::round(docPos.x / g) * g, std::round(docPos.y / g) * g};
        }
        panel_.addWidget(type, target, docPos);
        e->acceptProposedAction();
    }

private:
    static std::array<std::pair<Handle, QPointF>, 8> handlePoints(const QRectF& r) {
        return {{
            {Handle::TL, r.topLeft()},
            {Handle::T, {r.center().x(), r.top()}},
            {Handle::TR, r.topRight()},
            {Handle::R, {r.right(), r.center().y()}},
            {Handle::BR, r.bottomRight()},
            {Handle::B, {r.center().x(), r.bottom()}},
            {Handle::BL, r.bottomLeft()},
            {Handle::L, {r.left(), r.center().y()}},
        }};
    }

    Handle hitHandle(QPointF at) const {
        if (panel_.selected().isEmpty()) return Handle::None;
        const auto [scale, origin] = transform();
        const std::string target = panel_.selected().toStdString();
        for (const UiPlaced& p : panel_.layout()) {
            if (p.path != target) continue;
            const QRectF r(origin.x() + p.rect.x * scale, origin.y() + p.rect.y * scale, p.rect.z * scale, p.rect.w * scale);
            for (const auto& [h, pt] : handlePoints(r)) {
                if (std::abs(at.x() - pt.x()) <= kHandle && std::abs(at.y() - pt.y()) <= kHandle) return h;
            }
        }
        return Handle::None;
    }

    QString hitWidget(QPointF at) const {
        const glm::vec2 d = toDoc(at);
        const std::vector<UiPlaced> placed = panel_.layout();
        for (auto it = placed.rbegin(); it != placed.rend(); ++it) {
            const glm::vec4 r = it->rect;
            if (d.x >= r.x && d.y >= r.y && d.x < r.x + r.z && d.y < r.y + r.w) {
                return QString::fromStdString(it->path);
            }
        }
        return {};
    }

    glm::vec2 snapMove(const QString& selPath, glm::vec4 rect) {
        const float thresh = kSnapPixels / effectiveScale();
        const QString pPath = parentPath(selPath);
        const std::string selStd = selPath.toStdString();
        const glm::vec4 pc = panel_.parentContentRect(selPath);

        struct Line { float pos, lo, hi; };
        std::vector<Line> vx{{pc.x, pc.y, pc.y + pc.w}, {pc.x + pc.z * 0.5f, pc.y, pc.y + pc.w}, {pc.x + pc.z, pc.y, pc.y + pc.w}};
        std::vector<Line> hy{{pc.y, pc.x, pc.x + pc.z}, {pc.y + pc.w * 0.5f, pc.x, pc.x + pc.z}, {pc.y + pc.w, pc.x, pc.x + pc.z}};

        for (const UiPlaced& p : panel_.layout()) {
            if (p.path == selStd || QString::fromStdString(p.path).startsWith(selPath + QLatin1Char('/'))) continue;
            if (parentPath(QString::fromStdString(p.path)) != pPath) continue;
            vx.push_back({p.rect.x, p.rect.y, p.rect.y + p.rect.w});
            vx.push_back({p.rect.x + p.rect.z * 0.5f, p.rect.y, p.rect.y + p.rect.w});
            vx.push_back({p.rect.x + p.rect.z, p.rect.y, p.rect.y + p.rect.w});
            hy.push_back({p.rect.y, p.rect.x, p.rect.x + p.rect.z});
            hy.push_back({p.rect.y + p.rect.w * 0.5f, p.rect.x, p.rect.x + p.rect.z});
            hy.push_back({p.rect.y + p.rect.w, p.rect.x, p.rect.x + p.rect.z});
        }

        glm::vec2 adjust{0.0f};
        float bestX = thresh + 1.0f;
        SnapGuide guideX{};
        bool hasX = false;
        const std::array<float, 3> rx{rect.x, rect.x + rect.z * 0.5f, rect.x + rect.z};
        for (float cand : rx) {
            for (const Line& l : vx) {
                const float d = std::abs(l.pos - cand);
                if (d < bestX) {
                    bestX = d;
                    adjust.x = l.pos - cand;
                    guideX = {true, l.pos, std::min(l.lo, rect.y), std::max(l.hi, rect.y + rect.w)};
                    hasX = true;
                }
            }
        }
        float bestY = thresh + 1.0f;
        SnapGuide guideY{};
        bool hasY = false;
        const std::array<float, 3> ry{rect.y, rect.y + rect.w * 0.5f, rect.y + rect.w};
        for (float cand : ry) {
            for (const Line& l : hy) {
                const float d = std::abs(l.pos - cand);
                if (d < bestY) {
                    bestY = d;
                    adjust.y = l.pos - cand;
                    guideY = {false, l.pos, std::min(l.lo, rect.x), std::max(l.hi, rect.x + rect.z)};
                    hasY = true;
                }
            }
        }
        const float g = std::max(panel_.gridSize(), 1.0f);
        if (hasX) guides_.push_back(guideX);
        else adjust.x = std::round(rect.x / g) * g - rect.x;
        if (hasY) guides_.push_back(guideY);
        else adjust.y = std::round(rect.y / g) * g - rect.y;
        return adjust;
    }

    glm::vec4 snapResize(const QString&, glm::vec4 start, glm::vec4 edge) {
        const float g = std::max(panel_.gridSize(), 1.0f);
        if (edge.x != 0.0f) edge.x = std::round((start.x + edge.x) / g) * g - start.x;
        if (edge.y != 0.0f) edge.y = std::round((start.y + edge.y) / g) * g - start.y;
        if (edge.z != 0.0f) edge.z = std::round((start.x + start.z + edge.z) / g) * g - (start.x + start.z);
        if (edge.w != 0.0f) edge.w = std::round((start.y + start.w + edge.w) / g) * g - (start.y + start.w);
        return edge;
    }

    void startInlineEdit(const QString& path, const UiWidget& w) {
        closeInlineEditor(false);
        const auto [scale, origin] = transform();
        const glm::vec4 docR = panel_.widgetRect(path);
        const QRectF r(origin.x() + docR.x * scale, origin.y() + docR.y * scale, docR.z * scale, docR.w * scale);
        inlinePath_ = path;
        inlineEdit_ = new QLineEdit(QString::fromStdString(w.text), this);
        inlineEdit_->setGeometry(r.toRect().adjusted(-2, -2, 2, 2));
        inlineEdit_->setAlignment(w.type == UiWidget::Type::Button ? Qt::AlignCenter
                                                                   : (w.align == 1 ? Qt::AlignCenter : w.align == 2 ? Qt::AlignRight : Qt::AlignLeft));
        inlineEdit_->selectAll();
        inlineEdit_->show();
        inlineEdit_->setFocus();
        connect(inlineEdit_, &QLineEdit::returnPressed, this, [this] { closeInlineEditor(true); });
        connect(inlineEdit_, &QLineEdit::editingFinished, this, [this] { closeInlineEditor(true); });
    }

    void closeInlineEditor(bool commit) {
        if (inlineEdit_ == nullptr) return;
        QLineEdit* edit = inlineEdit_;
        const QString path = inlinePath_;
        inlineEdit_ = nullptr;
        inlinePath_.clear();
        const QString text = edit->text();
        edit->deleteLater();
        if (commit && !path.isEmpty()) {
            if (UiWidget* w = panel_.widgetAt(path); w != nullptr && w->text != text.toStdString()) {
                w->text = text.toStdString();
                panel_.changed();
            }
        }
    }

    void showCanvasContextMenu(QPointF at) {
        const QString hit = hitWidget(at);
        if (hit != panel_.selected()) panel_.select(hit);
        const glm::vec2 docPos = toDoc(at);
        const QString targetPanel = panel_.panelFor(hit);

        QMenu menu(this);
        QMenu* addMenu = menu.addMenu(app::theme::icon(QStringLiteral("plus")), tr("Add Widget Here"));
        for (UiWidget::Type t : {UiWidget::Type::Panel, UiWidget::Type::Label, UiWidget::Type::Button,
                                 UiWidget::Type::Checkbox, UiWidget::Type::Slider, UiWidget::Type::Image}) {
            addMenu->addAction(widgetTypeIcon(t), tr(typeLabel(t)), this,
                               [this, t, targetPanel, docPos] { panel_.addWidget(t, targetPanel, docPos); });
        }
        if (!panel_.selected().isEmpty()) {
            menu.addSeparator();
            menu.addAction(tr("Duplicate (Ctrl+D)"), this, [this] { panel_.duplicateWidget(panel_.selected()); });
            menu.addAction(tr("Copy (Ctrl+C)"), this, [this] { panel_.copyWidget(panel_.selected()); });
            menu.addAction(tr("Paste (Ctrl+V)"), this, [this] { panel_.pasteWidget(); });
            menu.addAction(tr("Wrap in Panel"), this, [this] { panel_.wrapInPanel(panel_.selected()); });
            QMenu* alignMenu = menu.addMenu(tr("Align in Parent"));
            alignMenu->addAction(tr("Left"), this, [this] { panel_.alignWidget(panel_.selected(), UiEditorPanel::AlignOp::Left); });
            alignMenu->addAction(tr("Center Horizontally"), this, [this] { panel_.alignWidget(panel_.selected(), UiEditorPanel::AlignOp::CenterH); });
            alignMenu->addAction(tr("Right"), this, [this] { panel_.alignWidget(panel_.selected(), UiEditorPanel::AlignOp::Right); });
            alignMenu->addSeparator();
            alignMenu->addAction(tr("Top"), this, [this] { panel_.alignWidget(panel_.selected(), UiEditorPanel::AlignOp::Top); });
            alignMenu->addAction(tr("Center Vertically"), this, [this] { panel_.alignWidget(panel_.selected(), UiEditorPanel::AlignOp::CenterV); });
            alignMenu->addAction(tr("Bottom"), this, [this] { panel_.alignWidget(panel_.selected(), UiEditorPanel::AlignOp::Bottom); });
            alignMenu->addSeparator();
            alignMenu->addAction(tr("Stretch to Fill Parent"), this, [this] { panel_.alignWidget(panel_.selected(), UiEditorPanel::AlignOp::StretchFill); });
            menu.addSeparator();
            menu.addAction(tr("Bring Forward"), this, [this] { panel_.select(panel_.moveInParent(panel_.selected(), 1)); });
            menu.addAction(tr("Send Backward"), this, [this] { panel_.select(panel_.moveInParent(panel_.selected(), -1)); });
            menu.addSeparator();
            menu.addAction(app::theme::icon(QStringLiteral("trash")), tr("Delete"), this, [this] { panel_.removeWidget(panel_.selected()); });
        } else if (!panel_.clipboard_.is_null()) {
            menu.addSeparator();
            menu.addAction(tr("Paste (Ctrl+V)"), this, [this, targetPanel] { panel_.pasteWidget(targetPanel); });
        }
        menu.exec(mapToGlobal(at.toPoint()));
    }

    // ---- Interactive Preview helpers ----
    QString previewHit(glm::vec2 doc, glm::vec4* outRect = nullptr) const {
        const auto placed = layoutUi(previewDoc_, panel_.resolution(), previewScroll_);
        for (auto it = placed.rbegin(); it != placed.rend(); ++it) {
            if (it->widget->type == UiWidget::Type::Panel || it->widget->type == UiWidget::Type::Label ||
                it->widget->type == UiWidget::Type::Image) {
                continue;
            }
            const glm::vec4 r = it->rect;
            if (doc.x >= r.x && doc.y >= r.y && doc.x < r.x + r.z && doc.y < r.y + r.w) {
                if (outRect != nullptr) *outRect = r;
                return QString::fromStdString(it->path);
            }
        }
        return {};
    }

    void handlePreviewPress(glm::vec2 doc) {
        glm::vec4 r{0.0f};
        const QString hit = previewHit(doc, &r);
        previewActive_ = hit;
        if (hit.isEmpty()) return;
        UiWidget* w = uiWidgetAt(previewDoc_.root, hit.toStdString());
        if (w != nullptr && w->type == UiWidget::Type::Slider && r.z > 0.0f) {
            const float t = std::clamp((doc.x - r.x) / r.z, 0.0f, 1.0f);
            w->value = w->min + t * (w->max - w->min);
            previewToast_ = tr("%1 = %2").arg(QString::fromStdString(w->name)).arg(w->value, 0, 'f', 2);
        }
        update();
    }

    void handlePreviewMove(glm::vec2 doc, bool leftDown) {
        if (leftDown && !previewActive_.isEmpty()) {
            const auto placed = layoutUi(previewDoc_, panel_.resolution(), previewScroll_);
            const std::string target = previewActive_.toStdString();
            for (const UiPlaced& p : placed) {
                if (p.path != target) continue;
                UiWidget* w = uiWidgetAt(previewDoc_.root, target);
                if (w != nullptr && w->type == UiWidget::Type::Slider && p.rect.z > 0.0f) {
                    const float t = std::clamp((doc.x - p.rect.x) / p.rect.z, 0.0f, 1.0f);
                    w->value = w->min + t * (w->max - w->min);
                    previewToast_ = tr("%1 = %2").arg(QString::fromStdString(w->name)).arg(w->value, 0, 'f', 2);
                    update();
                }
                break;
            }
            return;
        }
        const QString hit = previewHit(doc);
        if (hit != previewHovered_) {
            previewHovered_ = hit;
            setCursor(hit.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
            update();
        }
    }

    void handlePreviewRelease(const QString& active) {
        if (active != previewHovered_) return;
        UiWidget* w = uiWidgetAt(previewDoc_.root, active.toStdString());
        if (w == nullptr) return;
        if (w->type == UiWidget::Type::Button) {
            previewToast_ = tr("Clicked: %1").arg(QString::fromStdString(w->name));
        } else if (w->type == UiWidget::Type::Checkbox) {
            w->value = w->value != 0.0f ? 0.0f : 1.0f;
            previewToast_ = tr("%1: %2").arg(QString::fromStdString(w->name), w->value != 0.0f ? tr("On") : tr("Off"));
        }
    }

    UiEditorPanel& panel_;
    bool autoFit_ = true;
    float zoom_ = 1.0f;
    QPointF pan_{0.0, 0.0};
    bool panning_ = false;
    QElapsedTimer cursorThrottle_;
    bool spaceHeld_ = false;
    Handle handle_ = Handle::None;
    QPointF last_;
    glm::vec2 pressDoc_{0.0f};
    glm::vec2 dragStartOffsetMin_{0.0f};
    glm::vec2 dragStartOffsetMax_{0.0f};
    glm::vec2 dragStartSize_{0.0f};
    glm::vec4 dragStartRect_{0.0f};
    bool moved_ = false;
    QString hoveredPath_;
    std::vector<SnapGuide> guides_;
    bool dropPreviewActive_ = false;
    QPointF dropPreviewPos_;
    QLineEdit* inlineEdit_ = nullptr;
    QString inlinePath_;
    // Interactive Preview state (isolated from the edited document).
    UiDocument previewDoc_;
    std::map<std::string, float> previewScroll_;
    QString previewHovered_;
    QString previewActive_;
    QString previewToast_;
};

// ---- Panel ----------------------------------------------------------------------------------------

UiEditorPanel::UiEditorPanel(QString projectRoot, AssetPicker pickAsset, QWidget* parent)
    : QWidget(parent), root_(std::move(projectRoot)), pickAsset_(std::move(pickAsset)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    // ---- Top Toolbar ----
    auto* bar = new QHBoxLayout;
    bar->setSpacing(4);
    auto makeBtn = [&](const QString& icon, const QString& text, const QString& tip, bool checkable = false) {
        auto* b = new QToolButton;
        if (!icon.isEmpty()) b->setIcon(app::theme::icon(icon));
        if (!text.isEmpty()) {
            b->setText(text);
            b->setToolButtonStyle(icon.isEmpty() ? Qt::ToolButtonTextOnly : Qt::ToolButtonTextBesideIcon);
        }
        b->setToolTip(tip);
        b->setCheckable(checkable);
        bar->addWidget(b);
        return b;
    };
    auto addSep = [&] {
        auto* sep = new QFrame;
        sep->setFrameShape(QFrame::VLine);
        sep->setStyleSheet(QStringLiteral("color: #2c313b;"));
        bar->addWidget(sep);
    };

    setMinimumWidth(180);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    title_ = new QLabel(tr("Untitled UI (unsaved)"));
    title_->setStyleSheet(QStringLiteral("font-weight: 600; padding: 0 4px;"));
    title_->setMinimumWidth(0);
    title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    bar->addWidget(title_);

    auto* newBtn = makeBtn(QStringLiteral("plus"), tr("New…"), tr("Create a new UI document (.lui) in Content/UI"));
    auto* templateBtn = makeBtn(QStringLiteral("ui"), tr("Templates"), tr("Replace layout with a starter UI template"));
    templateBtn->setPopupMode(QToolButton::InstantPopup);
    auto* templateMenu = new QMenu(templateBtn);
    templateMenu->addAction(tr("Blank Screen"), this, [this] { applyTemplate(Template::Blank); });
    templateMenu->addAction(tr("Main Menu"), this, [this] { applyTemplate(Template::MainMenu); });
    templateMenu->addAction(tr("HUD Bar (Health + Score)"), this, [this] { applyTemplate(Template::HudBar); });
    templateMenu->addAction(tr("Settings Dialog"), this, [this] { applyTemplate(Template::SettingsDialog); });
    templateBtn->setMenu(templateMenu);

    addSep();
    auto* undoButton = makeBtn(QStringLiteral("undo"), {}, tr("Undo (Ctrl+Z)"));
    auto* redoButton = makeBtn(QStringLiteral("redo"), {}, tr("Redo (Ctrl+Shift+Z)"));
    auto* dupButton = makeBtn({}, tr("Dup"), tr("Duplicate selected widget (Ctrl+D)"));
    auto* removeButton = makeBtn(QStringLiteral("trash"), {}, tr("Remove selected widget (Delete)"));

    addSep();
    struct AlignBtnSpec { const char* label; const char* tip; AlignOp op; };
    for (const AlignBtnSpec& s : {
             AlignBtnSpec{"⇤", "Align Left in parent", AlignOp::Left},
             AlignBtnSpec{"↔", "Center Horizontally in parent", AlignOp::CenterH},
             AlignBtnSpec{"⇥", "Align Right in parent", AlignOp::Right},
             AlignBtnSpec{"⇡", "Align Top in parent", AlignOp::Top},
             AlignBtnSpec{"↕", "Center Vertically in parent", AlignOp::CenterV},
             AlignBtnSpec{"⇣", "Align Bottom in parent", AlignOp::Bottom},
             AlignBtnSpec{"⛶", "Stretch to fill parent", AlignOp::StretchFill},
         }) {
        auto* b = makeBtn({}, QString::fromUtf8(s.label), tr(s.tip));
        connect(b, &QToolButton::clicked, this, [this, op = s.op] { alignWidget(selected_, op); });
        alignButtons_.push_back(b);
    }

    bar->addStretch(1);

    gridButton_ = makeBtn(QStringLiteral("grid"), {}, tr("Show/hide alignment grid"), true);
    gridButton_->setChecked(showGrid_);
    snapButton_ = makeBtn({}, tr("Snap"), tr("Snap move & resize to grid and sibling guides (hold Alt to bypass)"), true);
    snapButton_->setChecked(snapToGrid_);
    gridSizeBox_ = new QComboBox;
    gridSizeBox_->setToolTip(tr("Grid spacing (pixels)"));
    for (int px : {4, 8, 16, 32}) gridSizeBox_->addItem(QStringLiteral("%1px").arg(px), px);
    gridSizeBox_->setCurrentIndex(1);  // 8px
    bar->addWidget(gridSizeBox_);

    previewButton_ = makeBtn(QStringLiteral("play"), tr("Preview"), tr("Test buttons, checkboxes, sliders & scrolling live"), true);

    addSep();
    resolutionBox_ = new QComboBox;
    resolutionBox_->setObjectName(QStringLiteral("uiResolution"));
    for (const auto& [label, w, h] : {std::tuple{"1280 × 720", 1280, 720}, std::tuple{"1920 × 1080", 1920, 1080},
                                      std::tuple{"2560 × 1440", 2560, 1440}, std::tuple{"800 × 600", 800, 600},
                                      std::tuple{"720 × 1280", 720, 1280}, std::tuple{"1080 × 1920", 1080, 1920}}) {
        resolutionBox_->addItem(QString::fromUtf8(label), QSize(w, h));
    }
    resolutionBox_->setToolTip(tr("Preview screen resolution (anchors keep widgets positioned across sizes)"));
    bar->addWidget(resolutionBox_);
    auto* flipRes = makeBtn({}, QStringLiteral("⇄"), tr("Flip landscape / portrait resolution"));

    auto* zoomOut = makeBtn({}, QStringLiteral("−"), tr("Zoom out"));
    zoomLabel_ = makeBtn({}, tr("Fit"), tr("Reset zoom to fit view (Ctrl+0)"));
    zoomLabel_->setMinimumWidth(46);
    auto* zoomIn = makeBtn({}, QStringLiteral("+"), tr("Zoom in"));

    addSep();
    auto* addToSceneButton = makeBtn(QStringLiteral("ui"), tr("Add to Scene"),
                                     tr("Save and attach this UI document to the active scene so it shows automatically in Play mode"));
    auto* saveButton = makeBtn(QStringLiteral("save"), tr("Save"), tr("Save (Ctrl+S)"));
    // Keep the dense UI toolbar inside a compact horizontal scroll container so UiEditorPanel never
    // inflates the main window's minimum width when tabbed in the bottom dock on 1080p/HiDPI screens.
    auto* barContainer = new QWidget;
    barContainer->setLayout(bar);
    auto* barScroll = new QScrollArea;
    barScroll->setWidget(barContainer);
    barScroll->setWidgetResizable(true);
    barScroll->setFrameShape(QFrame::NoFrame);
    barScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    barScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    barScroll->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    barScroll->setFixedHeight(barContainer->sizeHint().height() + 4);
    layout->addWidget(barScroll);

    // ---- Left Sidebar: Widget Palette + Hierarchy Tree ----
    auto* leftPane = new QWidget;
    leftPane->setMinimumWidth(80);
    auto* leftLayout = new QVBoxLayout(leftPane);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(6);

    auto* paletteHeader = new QLabel(tr("Widgets (click or drag)"));
    paletteHeader->setStyleSheet(QStringLiteral("font-weight: 600; color: #c7cdd8; padding: 2px 4px;"));
    leftLayout->addWidget(paletteHeader);

    auto* paletteGrid = new QGridLayout;
    paletteGrid->setContentsMargins(0, 0, 0, 0);
    paletteGrid->setSpacing(4);
    const std::array<UiWidget::Type, 6> kWidgetTypes = {
        UiWidget::Type::Panel, UiWidget::Type::Label, UiWidget::Type::Button,
        UiWidget::Type::Checkbox, UiWidget::Type::Slider, UiWidget::Type::Image};
    for (int i = 0; i < static_cast<int>(kWidgetTypes.size()); ++i) {
        auto* btn = new PaletteButton(kWidgetTypes[static_cast<std::size_t>(i)]);
        connect(btn, &QToolButton::clicked, this, [this, t = kWidgetTypes[static_cast<std::size_t>(i)]] { addWidget(t); });
        paletteGrid->addWidget(btn, i / 2, i % 2);
    }
    leftLayout->addLayout(paletteGrid);

    auto* treeHeaderRow = new QHBoxLayout;
    treeHeaderRow->setSpacing(3);
    auto* treeHeader = new QLabel(tr("Hierarchy"));
    treeHeader->setStyleSheet(QStringLiteral("font-weight: 600; color: #c7cdd8; padding: 2px 4px;"));
    treeHeaderRow->addWidget(treeHeader, 1);
    auto* upBtn = new QToolButton;
    upBtn->setText(QStringLiteral("↑"));
    upBtn->setToolTip(tr("Move up among siblings"));
    auto* downBtn = new QToolButton;
    downBtn->setText(QStringLiteral("↓"));
    downBtn->setToolTip(tr("Move down among siblings"));
    auto* outBtn = new QToolButton;
    outBtn->setText(QStringLiteral("↖"));
    outBtn->setToolTip(tr("Move out to parent panel"));
    treeHeaderRow->addWidget(upBtn);
    treeHeaderRow->addWidget(downBtn);
    treeHeaderRow->addWidget(outBtn);
    leftLayout->addLayout(treeHeaderRow);

    treeFilter_ = new QLineEdit;
    treeFilter_->setPlaceholderText(tr("Filter widgets…"));
    treeFilter_->setClearButtonEnabled(true);
    leftLayout->addWidget(treeFilter_);

    tree_ = new QTreeWidget;
    tree_->setColumnCount(2);
    tree_->setHeaderHidden(true);
    tree_->header()->setStretchLastSection(false);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    tree_->setColumnWidth(1, 26);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    tree_->setIndentation(14);
    leftLayout->addWidget(tree_, 1);

    // ---- Center Canvas ----
    canvas_ = new UiCanvas(*this);

    // ---- Right Properties Sidebar ----
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    properties_ = new QWidget;
    propLayout_ = new QVBoxLayout(properties_);
    propLayout_->setContentsMargins(6, 4, 6, 8);
    propLayout_->setSpacing(4);
    scroll->setWidget(properties_);
    scroll->setMinimumWidth(100);

    auto* split = new QSplitter;
    split->addWidget(leftPane);
    split->addWidget(canvas_);
    split->addWidget(scroll);
    split->setStretchFactor(1, 1);
    split->setSizes({225, 720, 305});
    layout->addWidget(split, 1);

    // ---- Signals & Shortcuts ----
    connect(newBtn, &QToolButton::clicked, this, &UiEditorPanel::createNewDocumentDialog);
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (!rebuilding_ && item != nullptr) select(item->data(0, Qt::UserRole).toString());
    });
    connect(tree_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int column) {
        if (rebuilding_ || item == nullptr || column != 1) return;
        const QString path = item->data(0, Qt::UserRole).toString();
        if (UiWidget* w = widgetAt(path)) {
            w->visible = !w->visible;
            changed();
        }
    });
    connect(tree_, &QTreeWidget::customContextMenuRequested, this, &UiEditorPanel::showTreeContextMenu);
    connect(treeFilter_, &QLineEdit::textChanged, this, [this] { rebuildTree(); });
    connect(removeButton, &QToolButton::clicked, this, [this] { removeWidget(selected_); });
    connect(dupButton, &QToolButton::clicked, this, [this] { duplicateWidget(selected_); });
    connect(upBtn, &QToolButton::clicked, this, [this] { select(moveInParent(selected_, -1)); });
    connect(downBtn, &QToolButton::clicked, this, [this] { select(moveInParent(selected_, 1)); });
    connect(outBtn, &QToolButton::clicked, this, [this] {
        if (selected_.isEmpty()) return;
        const QString p = parentPath(selected_);
        if (p.isEmpty()) return;  // already direct child of root
        reparentWidget(selected_, parentPath(p));
    });
    connect(undoButton, &QToolButton::clicked, this, &UiEditorPanel::undo);
    connect(redoButton, &QToolButton::clicked, this, &UiEditorPanel::redo);
    connect(saveButton, &QToolButton::clicked, this, &UiEditorPanel::save);
    connect(addToSceneButton, &QToolButton::clicked, this, [this] {
        if (file_.isEmpty() || dirty_) {
            if (!save()) return;
        }
        if (!file_.isEmpty()) emit addToSceneRequested(file_);
    });
    connect(gridButton_, &QToolButton::toggled, this, &UiEditorPanel::setShowGrid);
    connect(snapButton_, &QToolButton::toggled, this, &UiEditorPanel::setSnapToGrid);
    connect(gridSizeBox_, &QComboBox::currentIndexChanged, this, [this] {
        setGridSize(static_cast<float>(gridSizeBox_->currentData().toInt()));
    });
    connect(previewButton_, &QToolButton::toggled, this, &UiEditorPanel::setPreviewMode);
    connect(resolutionBox_, &QComboBox::currentIndexChanged, this, [this] {
        const QSize s = resolutionBox_->currentData().toSize();
        if (s.isValid()) setResolution({static_cast<float>(s.width()), static_cast<float>(s.height())});
    });
    connect(flipRes, &QToolButton::clicked, this, [this] { setResolution({resolution_.y, resolution_.x}); });
    connect(zoomIn, &QToolButton::clicked, this, [this] { setZoom(canvas_->effectiveScale() * 1.25f); });
    connect(zoomOut, &QToolButton::clicked, this, [this] { setZoom(canvas_->effectiveScale() / 1.25f); });
    connect(zoomLabel_, &QToolButton::clicked, this, &UiEditorPanel::fitView);

    auto isEditingText = [] {
        QWidget* fw = QApplication::focusWidget();
        return qobject_cast<QLineEdit*>(fw) != nullptr || qobject_cast<QAbstractSpinBox*>(fw) != nullptr;
    };
    auto shortcut = [this](const QKeySequence& keys, auto fn) {
        auto* s = new QShortcut(keys, this);
        s->setContext(Qt::WidgetWithChildrenShortcut);
        connect(s, &QShortcut::activated, this, fn);
    };
    shortcut(QKeySequence::Save, [this] { save(); });
    shortcut(QKeySequence::Undo, [this, isEditingText] { if (!isEditingText()) undo(); });
    shortcut(QKeySequence::Redo, [this, isEditingText] { if (!isEditingText()) redo(); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_D), [this, isEditingText] { if (!isEditingText()) duplicateWidget(selected_); });
    shortcut(QKeySequence::Copy, [this, isEditingText] { if (!isEditingText()) copyWidget(selected_); });
    shortcut(QKeySequence::Paste, [this, isEditingText] { if (!isEditingText()) pasteWidget(); });
    shortcut(QKeySequence(Qt::Key_Delete), [this, isEditingText] { if (!isEditingText()) removeWidget(selected_); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_0), [this] { fitView(); });

    // Start with an immediately editable blank UI document so users can build right away
    // without having to create a .lui file first; Save will ask for a filename.
    document_ = defaultUiDocument();
    committed_ = uiToJson(document_);
    rebuildTree();
    rebuildProperties();
    updateToolbarState();
}

UiEditorPanel::~UiEditorPanel() = default;

bool UiEditorPanel::open(const QString& file) {
    auto loaded = loadUiDocument(app::toPath(file));
    if (!loaded) {
        QMessageBox::warning(this, tr("UI Editor"), QString::fromStdString(loaded.error().message));
        return false;
    }
    file_ = file;
    document_ = std::move(*loaded);
    undo_.clear();
    redo_.clear();
    committed_ = uiToJson(document_);
    selected_.clear();
    images_.clear();
    if (previewMode_) setPreviewMode(false);
    dirty_ = true;
    setDirty(false);
    rebuildTree();
    rebuildProperties();
    updateToolbarState();
    canvas_->update();
    return true;
}

bool UiEditorPanel::save() {
    if (file_.isEmpty()) {
        bool ok = false;
        QString name = QInputDialog::getText(this, tr("Save UI Document"), tr("Screen name:"), QLineEdit::Normal,
                                             QStringLiteral("MainMenu"), &ok)
                           .trimmed();
        if (!ok || name.isEmpty()) return false;
        if (!name.endsWith(QLatin1String(".lui"))) name += QStringLiteral(".lui");
        const QString uiDir = QDir(root_).filePath(QStringLiteral("Content/UI"));
        QDir().mkpath(uiDir);
        file_ = QDir(uiDir).filePath(name);
    }
    if (auto written = saveUiDocument(document_, app::toPath(file_)); !written) {
        QMessageBox::warning(this, tr("UI Editor"), QString::fromStdString(written.error().message));
        return false;
    }
    title_->setText(QFileInfo(file_).fileName());
    setDirty(false);
    emit saved(file_);
    return true;
}

void UiEditorPanel::createNewDocumentDialog() {
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("New UI Document"), tr("Screen name:"), QLineEdit::Normal,
                                         QStringLiteral("MainMenu"), &ok)
                       .trimmed();
    if (!ok || name.isEmpty()) return;
    if (!name.endsWith(QLatin1String(".lui"))) name += QStringLiteral(".lui");
    const QString uiDir = QDir(root_).filePath(QStringLiteral("Content/UI"));
    QDir().mkpath(uiDir);
    const QString path = QDir(uiDir).filePath(name);
    if (QFileInfo::exists(path)) {
        QMessageBox::warning(this, tr("New UI Document"), tr("%1 already exists.").arg(name));
        return;
    }
    if (auto written = saveUiDocument(defaultUiDocument(), app::toPath(path)); !written) {
        QMessageBox::warning(this, tr("New UI Document"), QString::fromStdString(written.error().message));
        return;
    }
    open(path);
}

void UiEditorPanel::setDirty(bool dirty) {
    if (dirty_ == dirty) return;
    dirty_ = dirty;
    const QString label = file_.isEmpty() ? tr("Untitled UI") : QFileInfo(file_).fileName();
    title_->setText(label + (dirty ? QStringLiteral(" •") : QString()));
    emit dirtyChanged(dirty);
}

UiWidget* UiEditorPanel::widgetAt(const QString& path) { return uiWidgetAt(document_.root, path.toStdString()); }
const UiWidget* UiEditorPanel::widgetAt(const QString& path) const {
    return uiWidgetAt(const_cast<UiWidget&>(document_.root), path.toStdString());
}

glm::vec4 UiEditorPanel::parentContentRect(const QString& path) const {
    glm::vec4 content{0.0f, 0.0f, resolution_.x, resolution_.y};
    if (path.isEmpty()) return content;
    const std::string p = parentPath(path).toStdString();
    for (const UiPlaced& item : layout()) {
        if (item.path == p) {
            const glm::vec4 pad = item.widget->padding;
            return {item.rect.x + pad.x, item.rect.y + pad.y, std::max(item.rect.z - pad.x - pad.z, 0.0f),
                    std::max(item.rect.w - pad.y - pad.w, 0.0f)};
        }
    }
    return content;
}

glm::vec4 UiEditorPanel::widgetRect(const QString& path) const {
    const std::string s = path.toStdString();
    for (const UiPlaced& item : layout()) {
        if (item.path == s) return item.rect;
    }
    return {0.0f, 0.0f, 0.0f, 0.0f};
}

std::vector<UiPlaced> UiEditorPanel::layout() const { return layoutUi(document_, resolution_); }

void UiEditorPanel::changed() {
    nlohmann::json now = uiToJson(document_);
    if (now == committed_) return;
    undo_.push_back(std::move(committed_));
    committed_ = std::move(now);
    redo_.clear();
    setDirty(true);
    if (previewMode_) canvas_->resetPreview();
    refreshViews();
}

void UiEditorPanel::refreshViews() {
    rebuildTree();
    for (const Refresher& r : refreshers_) r();
    updateToolbarState();
    canvas_->update();
}

void UiEditorPanel::updateToolbarState() {
    const UiWidget* parent = selected_.isEmpty() ? nullptr : widgetAt(parentPath(selected_));
    const bool canAlign = !selected_.isEmpty() && parent != nullptr && parent->layout == UiWidget::Layout::None;
    for (QToolButton* b : alignButtons_) b->setEnabled(canAlign);
    if (zoomLabel_ != nullptr && canvas_ != nullptr) {
        zoomLabel_->setText(canvas_->isAutoFit() ? tr("Fit")
                                                 : QStringLiteral("%1%").arg(static_cast<int>(std::lround(canvas_->effectiveScale() * 100.0f))));
    }
}

void UiEditorPanel::undo() {
    if (undo_.empty()) return;
    redo_.push_back(std::move(committed_));
    committed_ = std::move(undo_.back());
    undo_.pop_back();
    if (auto doc = uiFromJson(committed_)) document_ = std::move(*doc);
    if (widgetAt(selected_) == nullptr) selected_.clear();
    setDirty(true);
    if (previewMode_) canvas_->resetPreview();
    rebuildTree();
    rebuildProperties();
    updateToolbarState();
    canvas_->update();
}

void UiEditorPanel::redo() {
    if (redo_.empty()) return;
    undo_.push_back(std::move(committed_));
    committed_ = std::move(redo_.back());
    redo_.pop_back();
    if (auto doc = uiFromJson(committed_)) document_ = std::move(*doc);
    if (widgetAt(selected_) == nullptr) selected_.clear();
    setDirty(true);
    if (previewMode_) canvas_->resetPreview();
    rebuildTree();
    rebuildProperties();
    updateToolbarState();
    canvas_->update();
}

std::string UiEditorPanel::uniqueName(const std::string& base) const {
    std::string clean = base.empty() ? std::string("Widget") : base;
    if (findUiWidget(document_.root, clean) == nullptr) return clean;
    for (int n = 2;; ++n) {
        std::string cand = std::format("{}{}", clean, n);
        if (findUiWidget(document_.root, cand) == nullptr) return cand;
    }
}

void UiEditorPanel::makeNamesUnique(UiWidget& w) const {
    w.name = uniqueName(w.name);
    for (UiWidget& c : w.children) makeNamesUnique(c);
}

QString UiEditorPanel::panelFor(const QString& path) const {
    const UiWidget* w = widgetAt(path);
    if (w != nullptr && w->type == UiWidget::Type::Panel) return path;
    return w != nullptr ? parentPath(path) : QString();
}

QString UiEditorPanel::addWidget(UiWidget::Type type, const QString& parent, std::optional<glm::vec2> screenPos) {
    const QString into = panelFor(parent.isNull() ? selected_ : parent);
    UiWidget* panel = widgetAt(into);
    if (panel == nullptr || panel->type != UiWidget::Type::Panel) return {};
    UiWidget w;
    w.type = type;
    w.name = uniqueName(typeLabel(type));
    glm::vec2 defaultSize{160.0f, 40.0f};
    switch (type) {
        case UiWidget::Type::Panel:
            w.color = {0.06f, 0.07f, 0.09f, 0.82f};
            defaultSize = {300.0f, 200.0f};
            w.size = {0.0f, 120.0f};
            w.padding = glm::vec4(10.0f);
            break;
        case UiWidget::Type::Label:
            w.text = "Label";
            defaultSize = {160.0f, 40.0f};
            break;
        case UiWidget::Type::Button:
            w.text = "Button";
            defaultSize = {200.0f, 48.0f};
            w.size = {0.0f, 48.0f};
            break;
        case UiWidget::Type::Checkbox:
            w.text = "Option";
            defaultSize = {200.0f, 36.0f};
            break;
        case UiWidget::Type::Slider:
            w.text = "Value";
            defaultSize = {260.0f, 40.0f};
            w.value = 0.5f;
            break;
        case UiWidget::Type::Image:
            defaultSize = {64.0f, 64.0f};
            w.size = {64.0f, 64.0f};
            break;
    }
    const float stagger = static_cast<float>(panel->children.size() % 8) * 24.0f;
    w.offsetMin = {40.0f + stagger, 40.0f + stagger};
    w.offsetMax = w.offsetMin + defaultSize;
    if (screenPos && panel->layout == UiWidget::Layout::None) {
        // Place centred on the dropped screen position inside the target panel's content area.
        glm::vec4 pc{0.0f, 0.0f, resolution_.x, resolution_.y};
        for (const UiPlaced& p : layout()) {
            if (p.path == into.toStdString()) {
                const glm::vec4 pad = p.widget->padding;
                pc = {p.rect.x + pad.x, p.rect.y + pad.y, p.rect.z - pad.x - pad.z, p.rect.w - pad.y - pad.w};
                break;
            }
        }
        const glm::vec2 topLeft = *screenPos - glm::vec2(pc.x, pc.y) - defaultSize * 0.5f;
        w.offsetMin = topLeft;
        w.offsetMax = topLeft + defaultSize;
    }
    panel->children.push_back(std::move(w));
    const QString path = childPath(into, static_cast<int>(panel->children.size()) - 1);
    selected_ = path;
    changed();
    rebuildProperties();
    return path;
}

bool UiEditorPanel::removeWidget(const QString& path) {
    if (path.isEmpty()) return false;  // the root stays
    UiWidget* parent = widgetAt(parentPath(path));
    const int index = indexOf(path);
    if (parent == nullptr || index < 0 || index >= static_cast<int>(parent->children.size())) return false;
    parent->children.erase(parent->children.begin() + index);
    selected_.clear();
    changed();
    rebuildProperties();
    return true;
}

QString UiEditorPanel::duplicateWidget(const QString& path) {
    if (path.isEmpty()) return {};
    UiWidget* parent = widgetAt(parentPath(path));
    const int index = indexOf(path);
    if (parent == nullptr || index < 0 || index >= static_cast<int>(parent->children.size())) return {};
    UiWidget copy = parent->children[static_cast<std::size_t>(index)];
    makeNamesUnique(copy);
    if (parent->layout == UiWidget::Layout::None) {
        copy.offsetMin += glm::vec2(16.0f, 16.0f);
        copy.offsetMax += glm::vec2(16.0f, 16.0f);
    }
    const int insertAt = index + 1;
    parent->children.insert(parent->children.begin() + insertAt, std::move(copy));
    const QString created = childPath(parentPath(path), insertAt);
    selected_ = created;
    changed();
    rebuildProperties();
    return created;
}

QString UiEditorPanel::wrapInPanel(const QString& path) {
    if (path.isEmpty()) return {};
    UiWidget* parent = widgetAt(parentPath(path));
    const int index = indexOf(path);
    if (parent == nullptr || index < 0 || index >= static_cast<int>(parent->children.size())) return {};
    UiWidget& target = parent->children[static_cast<std::size_t>(index)];
    UiWidget wrapper;
    wrapper.type = UiWidget::Type::Panel;
    wrapper.name = uniqueName("Panel");
    wrapper.color = {0.06f, 0.07f, 0.09f, 0.65f};
    wrapper.padding = glm::vec4(10.0f);
    wrapper.anchorMin = target.anchorMin;
    wrapper.anchorMax = target.anchorMax;
    wrapper.offsetMin = target.offsetMin - glm::vec2(10.0f);
    wrapper.offsetMax = target.offsetMax + glm::vec2(10.0f);
    wrapper.size = target.size;
    wrapper.layout = UiWidget::Layout::Vertical;
    UiWidget moved = std::move(target);
    moved.anchorMin = {0.0f, 0.0f};
    moved.anchorMax = {0.0f, 0.0f};
    moved.offsetMin = {0.0f, 0.0f};
    wrapper.children.push_back(std::move(moved));
    parent->children[static_cast<std::size_t>(index)] = std::move(wrapper);
    selected_ = path;
    changed();
    rebuildProperties();
    return path;
}

QString UiEditorPanel::reparentWidget(const QString& path, const QString& newParentPath, int insertIndex) {
    if (path.isEmpty()) return {};
    if (isDescendantOrSame(newParentPath, path)) return {};
    UiWidget* oldParent = widgetAt(parentPath(path));
    UiWidget* newParent = widgetAt(newParentPath);
    const int oldIdx = indexOf(path);
    if (oldParent == nullptr || newParent == nullptr || newParent->type != UiWidget::Type::Panel) return {};
    if (oldIdx < 0 || oldIdx >= static_cast<int>(oldParent->children.size())) return {};

    UiWidget item = std::move(oldParent->children[static_cast<std::size_t>(oldIdx)]);
    oldParent->children.erase(oldParent->children.begin() + oldIdx);
    // Re-resolve newParent in case removing from an ancestor shifted indices.
    QString adjustedParent = newParentPath;
    if (parentPath(path) == parentPath(newParentPath) && !newParentPath.isEmpty()) {
        const int npIdx = indexOf(newParentPath);
        if (npIdx > oldIdx) adjustedParent = childPath(parentPath(newParentPath), npIdx - 1);
    }
    newParent = widgetAt(adjustedParent);
    if (newParent == nullptr) return {};
    const int idx = insertIndex < 0 || insertIndex > static_cast<int>(newParent->children.size())
                        ? static_cast<int>(newParent->children.size())
                        : insertIndex;
    newParent->children.insert(newParent->children.begin() + idx, std::move(item));
    const QString created = childPath(adjustedParent, idx);
    selected_ = created;
    changed();
    rebuildProperties();
    return created;
}

void UiEditorPanel::copyWidget(const QString& path) {
    const UiWidget* w = widgetAt(path);
    if (w == nullptr || path.isEmpty()) return;
    UiDocument tmp;
    tmp.root = *w;
    clipboard_ = uiToJson(tmp)["root"];
}

QString UiEditorPanel::pasteWidget(const QString& parent) {
    if (clipboard_.is_null()) return {};
    const QString into = panelFor(parent.isNull() ? selected_ : parent);
    UiWidget* panel = widgetAt(into);
    if (panel == nullptr || panel->type != UiWidget::Type::Panel) return {};
    nlohmann::json wrap = {{"version", 1}, {"root", {{"type", "panel"}, {"name", "Root"}, {"children", nlohmann::json::array({clipboard_})}}}};
    auto parsed = uiFromJson(wrap);
    if (!parsed || parsed->root.children.empty()) return {};
    UiWidget item = std::move(parsed->root.children.front());
    makeNamesUnique(item);
    if (panel->layout == UiWidget::Layout::None) {
        item.offsetMin += glm::vec2(16.0f, 16.0f);
        item.offsetMax += glm::vec2(16.0f, 16.0f);
    }
    panel->children.push_back(std::move(item));
    const QString path = childPath(into, static_cast<int>(panel->children.size()) - 1);
    selected_ = path;
    changed();
    rebuildProperties();
    return path;
}

void UiEditorPanel::alignWidget(const QString& path, AlignOp op) {
    UiWidget* w = widgetAt(path);
    const UiWidget* parent = path.isEmpty() ? nullptr : widgetAt(parentPath(path));
    if (w == nullptr || parent == nullptr || parent->layout != UiWidget::Layout::None) return;
    const glm::vec4 pc = parentContentRect(path);
    const glm::vec4 r = widgetRect(path);
    if (op == AlignOp::StretchFill) {
        w->anchorMin = {0.0f, 0.0f};
        w->anchorMax = {1.0f, 1.0f};
        w->offsetMin = {0.0f, 0.0f};
        w->offsetMax = {0.0f, 0.0f};
        changed();
        rebuildProperties();
        return;
    }
    glm::vec2 delta{0.0f};
    switch (op) {
        case AlignOp::Left: delta.x = pc.x - r.x; break;
        case AlignOp::CenterH: delta.x = (pc.x + pc.z * 0.5f) - (r.x + r.z * 0.5f); break;
        case AlignOp::Right: delta.x = (pc.x + pc.z) - (r.x + r.z); break;
        case AlignOp::Top: delta.y = pc.y - r.y; break;
        case AlignOp::CenterV: delta.y = (pc.y + pc.w * 0.5f) - (r.y + r.w * 0.5f); break;
        case AlignOp::Bottom: delta.y = (pc.y + pc.w) - (r.y + r.w); break;
        case AlignOp::StretchFill: break;
    }
    w->offsetMin += delta;
    w->offsetMax += delta;
    changed();
}

void UiEditorPanel::applyTemplate(Template templ) {
    UiDocument doc = defaultUiDocument();
    auto makeWidget = [](UiWidget::Type t, std::string name, std::string text = {}, glm::vec2 size = {0.0f, 44.0f}) {
        UiWidget w;
        w.type = t;
        w.name = std::move(name);
        w.text = std::move(text);
        w.size = size;
        return w;
    };
    switch (templ) {
        case Template::Blank: break;
        case Template::MainMenu: {
            UiWidget card = makeWidget(UiWidget::Type::Panel, "MenuCard");
            card.anchorMin = card.anchorMax = {0.5f, 0.5f};
            card.offsetMin = {-180.0f, -190.0f};
            card.offsetMax = {180.0f, 190.0f};
            card.color = {0.06f, 0.07f, 0.10f, 0.88f};
            card.layout = UiWidget::Layout::Vertical;
            card.padding = glm::vec4(24.0f);
            card.spacing = 12.0f;
            UiWidget title = makeWidget(UiWidget::Type::Label, "Title", "MY GAME", {0.0f, 52.0f});
            title.fontSize = 34.0f;
            title.align = 1;
            card.children.push_back(std::move(title));
            card.children.push_back(makeWidget(UiWidget::Type::Button, "Play", "Play", {0.0f, 48.0f}));
            card.children.push_back(makeWidget(UiWidget::Type::Button, "Options", "Options", {0.0f, 48.0f}));
            card.children.push_back(makeWidget(UiWidget::Type::Button, "Quit", "Quit", {0.0f, 48.0f}));
            doc.root.children.push_back(std::move(card));
            break;
        }
        case Template::HudBar: {
            UiWidget topBar = makeWidget(UiWidget::Type::Panel, "TopHud");
            topBar.anchorMin = {0.0f, 0.0f};
            topBar.anchorMax = {1.0f, 0.0f};
            topBar.offsetMin = {16.0f, 16.0f};
            topBar.offsetMax = {-16.0f, 72.0f};
            topBar.color = {0.05f, 0.06f, 0.09f, 0.72f};
            topBar.layout = UiWidget::Layout::Horizontal;
            topBar.padding = {16.0f, 8.0f, 16.0f, 8.0f};
            topBar.spacing = 18.0f;
            UiWidget hp = makeWidget(UiWidget::Type::Slider, "Health", "HP", {260.0f, 0.0f});
            hp.min = 0.0f;
            hp.max = 100.0f;
            hp.value = 100.0f;
            topBar.children.push_back(std::move(hp));
            UiWidget score = makeWidget(UiWidget::Type::Label, "Score", "Score: 0", {200.0f, 0.0f});
            score.fontSize = 24.0f;
            score.color = {1.0f, 0.86f, 0.35f, 1.0f};
            topBar.children.push_back(std::move(score));
            doc.root.children.push_back(std::move(topBar));
            break;
        }
        case Template::SettingsDialog: {
            UiWidget dlg = makeWidget(UiWidget::Type::Panel, "Settings");
            dlg.anchorMin = dlg.anchorMax = {0.5f, 0.5f};
            dlg.offsetMin = {-230.0f, -180.0f};
            dlg.offsetMax = {230.0f, 180.0f};
            dlg.color = {0.07f, 0.08f, 0.11f, 0.92f};
            dlg.layout = UiWidget::Layout::Vertical;
            dlg.padding = glm::vec4(20.0f);
            dlg.spacing = 12.0f;
            UiWidget heading = makeWidget(UiWidget::Type::Label, "Heading", "Settings", {0.0f, 40.0f});
            heading.fontSize = 28.0f;
            heading.align = 1;
            dlg.children.push_back(std::move(heading));
            UiWidget vol = makeWidget(UiWidget::Type::Slider, "MasterVolume", "Volume", {0.0f, 42.0f});
            vol.value = 0.8f;
            dlg.children.push_back(std::move(vol));
            UiWidget vsync = makeWidget(UiWidget::Type::Checkbox, "Vsync", "V-Sync", {0.0f, 38.0f});
            vsync.value = 1.0f;
            dlg.children.push_back(std::move(vsync));
            UiWidget fs = makeWidget(UiWidget::Type::Checkbox, "Fullscreen", "Fullscreen", {0.0f, 38.0f});
            dlg.children.push_back(std::move(fs));
            UiWidget row = makeWidget(UiWidget::Type::Panel, "Buttons", {}, {0.0f, 48.0f});
            row.color = glm::vec4(0.0f);
            row.layout = UiWidget::Layout::Grid;
            row.columns = 2;
            row.spacing = 12.0f;
            row.children.push_back(makeWidget(UiWidget::Type::Button, "Back", "Back", {0.0f, 44.0f}));
            row.children.push_back(makeWidget(UiWidget::Type::Button, "Apply", "Apply", {0.0f, 44.0f}));
            dlg.children.push_back(std::move(row));
            doc.root.children.push_back(std::move(dlg));
            break;
        }
    }
    document_ = std::move(doc);
    selected_ = document_.root.children.empty() ? QString() : QStringLiteral("0");
    changed();
    rebuildProperties();
}

QString UiEditorPanel::moveInParent(const QString& path, int delta) {
    if (path.isEmpty()) return path;
    UiWidget* parent = widgetAt(parentPath(path));
    const int index = indexOf(path);
    const int target = index + delta;
    if (parent == nullptr || target < 0 || target >= static_cast<int>(parent->children.size())) return path;
    std::swap(parent->children[static_cast<std::size_t>(index)], parent->children[static_cast<std::size_t>(target)]);
    const QString moved = childPath(parentPath(path), target);
    selected_ = moved;
    changed();
    return moved;
}

void UiEditorPanel::select(const QString& path) {
    if (path == selected_ && !path.isNull()) return;
    selected_ = widgetAt(path) != nullptr ? path : QString();
    rebuildTree();
    rebuildProperties();
    updateToolbarState();
    canvas_->update();
}

void UiEditorPanel::moveWidget(const QString& path, glm::vec2 delta, bool commit) {
    UiWidget* w = widgetAt(path);
    const UiWidget* parent = widgetAt(parentPath(path));
    if (w == nullptr || path.isEmpty() || parent == nullptr || parent->layout != UiWidget::Layout::None) return;
    w->offsetMin += delta;
    w->offsetMax += delta;
    if (commit) {
        changed();
    } else {
        canvas_->update();
        for (const Refresher& r : refreshers_) r();
    }
}

void UiEditorPanel::moveWidget(const QString& path, glm::vec2 delta) { moveWidget(path, delta, true); }

void UiEditorPanel::resizeWidget(const QString& path, glm::vec2 delta, bool commit) {
    UiWidget* w = widgetAt(path);
    const UiWidget* parent = widgetAt(parentPath(path));
    if (w == nullptr || path.isEmpty() || parent == nullptr) return;
    if (parent->layout == UiWidget::Layout::None) {
        w->offsetMax += delta;
    } else {
        if (parent->layout == UiWidget::Layout::Horizontal) w->size.x = std::max(w->size.x + delta.x, 1.0f);
        w->size.y = std::max(w->size.y + delta.y, 1.0f);
    }
    if (commit) {
        changed();
    } else {
        canvas_->update();
        for (const Refresher& r : refreshers_) r();
    }
}

void UiEditorPanel::resizeWidget(const QString& path, glm::vec2 delta) { resizeWidget(path, delta, true); }

void UiEditorPanel::resizeWidgetEdges(const QString& path, glm::vec4 edgeDelta, bool commit) {
    UiWidget* w = widgetAt(path);
    const UiWidget* parent = widgetAt(parentPath(path));
    if (w == nullptr || path.isEmpty() || parent == nullptr) return;
    if (parent->layout == UiWidget::Layout::None) {
        w->offsetMin += glm::vec2(edgeDelta.x, edgeDelta.y);
        w->offsetMax += glm::vec2(edgeDelta.z, edgeDelta.w);
    } else {
        resizeWidget(path, {edgeDelta.z - edgeDelta.x, edgeDelta.w - edgeDelta.y}, commit);
        return;
    }
    if (commit) {
        changed();
    } else {
        canvas_->update();
        for (const Refresher& r : refreshers_) r();
    }
}

void UiEditorPanel::setAnchors(const QString& path, glm::vec2 anchorMin, glm::vec2 anchorMax) {
    UiWidget* w = widgetAt(path);
    if (w == nullptr) return;
    const glm::vec4 rect = widgetRect(path);
    const glm::vec4 content = parentContentRect(path);
    const glm::vec2 origin(content.x, content.y), size(content.z, content.w);
    w->anchorMin = anchorMin;
    w->anchorMax = anchorMax;
    w->offsetMin = glm::vec2(rect.x, rect.y) - (origin + anchorMin * size);
    w->offsetMax = glm::vec2(rect.x + rect.z, rect.y + rect.w) - (origin + anchorMax * size);
    changed();
    rebuildProperties();
}

void UiEditorPanel::editSelected(const std::function<void(UiWidget&)>& edit) {
    if (UiWidget* w = widgetAt(selected_)) {
        edit(*w);
        changed();
    }
}

void UiEditorPanel::setResolution(glm::vec2 size) {
    resolution_ = glm::max(size, glm::vec2(16.0f));
    updateToolbarState();
    canvas_->update();
}

void UiEditorPanel::setShowGrid(bool show) {
    showGrid_ = show;
    if (gridButton_ != nullptr) {
        const QSignalBlocker block(gridButton_);
        gridButton_->setChecked(show);
    }
    canvas_->update();
}

void UiEditorPanel::setSnapToGrid(bool snap) {
    snapToGrid_ = snap;
    if (snapButton_ != nullptr) {
        const QSignalBlocker block(snapButton_);
        snapButton_->setChecked(snap);
    }
}

void UiEditorPanel::setGridSize(float px) {
    gridSize_ = std::clamp(px, 2.0f, 128.0f);
    canvas_->update();
}

void UiEditorPanel::setZoom(float zoom) {
    canvas_->setZoom(zoom);
    updateToolbarState();
}

float UiEditorPanel::zoom() const noexcept { return canvas_->effectiveScale(); }

void UiEditorPanel::fitView() {
    canvas_->setZoom(0.0f);
    updateToolbarState();
}

void UiEditorPanel::setPreviewMode(bool preview) {
    previewMode_ = preview;
    if (previewButton_ != nullptr) {
        const QSignalBlocker block(previewButton_);
        previewButton_->setChecked(preview);
    }
    if (preview) canvas_->resetPreview();
    canvas_->update();
}

QImage UiEditorPanel::canvasImage() const {
    QImage image(canvas_->size().isEmpty() ? QSize(640, 360) : canvas_->size(), QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter p(&image);
    canvas_->draw(p);
    return image;
}

QImage UiEditorPanel::image(const std::string& key) {
    if (key.empty() || key.find('#') != std::string::npos) return {};
    const auto it = images_.find(key);
    if (it != images_.end()) return it->second;
    QImage loaded(QDir(root_).filePath(QString::fromStdString(key)));
    return images_[key] = loaded;
}

void UiEditorPanel::showTreeContextMenu(const QPoint& pos) {
    QTreeWidgetItem* item = tree_->itemAt(pos);
    const QString path = item != nullptr ? item->data(0, Qt::UserRole).toString() : QString();
    if (item != nullptr) select(path);
    const QString targetPanel = panelFor(path);

    QMenu menu(this);
    QMenu* addMenu = menu.addMenu(app::theme::icon(QStringLiteral("plus")), tr("Add Child"));
    for (UiWidget::Type t : {UiWidget::Type::Panel, UiWidget::Type::Label, UiWidget::Type::Button,
                             UiWidget::Type::Checkbox, UiWidget::Type::Slider, UiWidget::Type::Image}) {
        addMenu->addAction(widgetTypeIcon(t), tr(typeLabel(t)), this, [this, t, targetPanel] { addWidget(t, targetPanel); });
    }
    if (!path.isEmpty()) {
        menu.addSeparator();
        menu.addAction(tr("Duplicate (Ctrl+D)"), this, [this, path] { duplicateWidget(path); });
        menu.addAction(tr("Copy"), this, [this, path] { copyWidget(path); });
        menu.addAction(tr("Paste"), this, [this, targetPanel] { pasteWidget(targetPanel); });
        menu.addAction(tr("Wrap in Panel"), this, [this, path] { wrapInPanel(path); });
        menu.addSeparator();
        menu.addAction(tr("Move Up"), this, [this, path] { select(moveInParent(path, -1)); });
        menu.addAction(tr("Move Down"), this, [this, path] { select(moveInParent(path, 1)); });
        if (!parentPath(path).isEmpty()) {
            menu.addAction(tr("Move Out to Parent"), this, [this, path] { reparentWidget(path, parentPath(parentPath(path))); });
        }
        menu.addAction(tr("Toggle Visibility"), this, [this, path] {
            if (UiWidget* w = widgetAt(path)) {
                w->visible = !w->visible;
                changed();
            }
        });
        menu.addSeparator();
        menu.addAction(app::theme::icon(QStringLiteral("trash")), tr("Delete"), this, [this, path] { removeWidget(path); });
    }
    menu.exec(tree_->viewport()->mapToGlobal(pos));
}

void UiEditorPanel::rebuildTree() {
    rebuilding_ = true;
    tree_->clear();
    const QString filter = treeFilter_ != nullptr ? treeFilter_->text().trimmed() : QString();
    QTreeWidgetItem* current = nullptr;

    auto matches = [&](auto& self, const UiWidget& w) -> bool {
        if (filter.isEmpty()) return true;
        if (QString::fromStdString(w.name).contains(filter, Qt::CaseInsensitive) ||
            QString::fromStdString(w.text).contains(filter, Qt::CaseInsensitive) ||
            QString::fromLatin1(typeLabel(w.type)).contains(filter, Qt::CaseInsensitive)) {
            return true;
        }
        for (const UiWidget& c : w.children) {
            if (self(self, c)) return true;
        }
        return false;
    };

    auto add = [&](auto& self, const UiWidget& w, const QString& path, QTreeWidgetItem* parent) -> void {
        if (!matches(matches, w)) return;
        auto* item = parent == nullptr ? new QTreeWidgetItem(tree_) : new QTreeWidgetItem(parent);
        QString label = QString::fromStdString(w.name);
        if (!w.text.empty() && w.text != w.name) {
            QString preview = QString::fromStdString(w.text);
            if (preview.size() > 14) preview = preview.left(13) + QStringLiteral("…");
            label += QStringLiteral("  \"%1\"").arg(preview);
        }
        item->setIcon(0, widgetTypeIcon(w.type));
        item->setText(0, label);
        item->setData(0, Qt::UserRole, path);
        item->setText(1, w.visible ? QStringLiteral("●") : QStringLiteral("○"));
        item->setTextAlignment(1, Qt::AlignCenter);
        item->setToolTip(1, w.visible ? tr("Visible (click to hide)") : tr("Hidden (click to show)"));
        if (!w.visible) {
            item->setForeground(0, QColor(125, 130, 140));
            item->setForeground(1, QColor(100, 105, 115));
        } else {
            item->setForeground(1, QColor(120, 190, 145));
        }
        if (path == selected_) current = item;
        for (std::size_t i = 0; i < w.children.size(); ++i) {
            self(self, w.children[i], childPath(path, static_cast<int>(i)), item);
        }
    };
    add(add, document_.root, QString(), nullptr);
    tree_->expandAll();
    if (current != nullptr) tree_->setCurrentItem(current);
    rebuilding_ = false;
}

void UiEditorPanel::rebuildProperties() {
    refreshers_.clear();
    fieldDescs_.clear();
    while (QLayoutItem* item = propLayout_->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }

    UiWidget* selected = widgetAt(selected_);
    if (selected == nullptr) {
        auto* hint = new QLabel(tr("Select a widget on the canvas or in the Hierarchy."));
        hint->setWordWrap(true);
        hint->setProperty("muted", true);
        hint->setContentsMargins(6, 10, 6, 6);
        propLayout_->addWidget(hint);
        propLayout_->addStretch(1);
        return;
    }

    const UiWidget::Type type = selected->type;
    const UiWidget* parent = selected_.isEmpty() ? nullptr : widgetAt(parentPath(selected_));
    const bool anchored = parent == nullptr || parent->layout == UiWidget::Layout::None;

    auto addField = [&](QFormLayout* form, const char* label, FieldKind kind,
                        std::function<FieldValue(const UiWidget&)> get,
                        std::function<void(UiWidget&, const FieldValue&)> set, float min = -1.0e6f, float max = 1.0e6f,
                        float step = 1.0f, std::vector<std::string> labels = {}) {
        auto desc = std::make_unique<FieldDesc>();
        desc->id = label;
        desc->label = label;
        desc->kind = kind;
        desc->min = min;
        desc->max = max;
        desc->step = step;
        desc->enumLabels = std::move(labels);
        FieldGetter getter = [this, get] {
            const UiWidget* w = widgetAt(selected_);
            return w != nullptr ? get(*w) : FieldValue(0.0f);
        };
        FieldSetter setter = [this, set](const FieldValue& v) { editSelected([&](UiWidget& w) { set(w, v); }); };
        QWidget* editor = createFieldEditor(*desc, std::move(getter), std::move(setter), refreshers_, pickAsset_);
        form->addRow(mutedLabel(tr(label)), editor);
        fieldDescs_.push_back(std::move(desc));
    };
    auto addNumber = [&](QFormLayout* form, const char* label, float UiWidget::*member, float min = -1.0e6f,
                         float max = 1.0e6f, float step = 1.0f) {
        addField(form, label, FieldKind::Float, [member](const UiWidget& w) { return FieldValue(w.*member); },
                 [member](UiWidget& w, const FieldValue& v) { w.*member = std::get<float>(v); }, min, max, step);
    };
    auto addText = [&](QFormLayout* form, const char* label, std::string UiWidget::*member,
                       FieldKind kind = FieldKind::String) {
        addField(form, label, kind, [member](const UiWidget& w) { return FieldValue(w.*member); },
                 [member](UiWidget& w, const FieldValue& v) { w.*member = std::get<std::string>(v); });
    };
    auto addFlag = [&](QFormLayout* form, const char* label, bool UiWidget::*member) {
        addField(form, label, FieldKind::Bool, [member](const UiWidget& w) { return FieldValue(w.*member); },
                 [member](UiWidget& w, const FieldValue& v) { w.*member = std::get<bool>(v); });
    };

    // ---- 1. Widget Identity Card ----
    {
        auto* card = new Section(tr(typeLabel(type)), widgetTypeIcon(type), false);
        auto* form = makeCardForm(card->body());
        addText(form, "Name", &UiWidget::name);
        addFlag(form, "Visible", &UiWidget::visible);
        if (!selected_.isEmpty()) {
            auto* actions = new QHBoxLayout;
            actions->setSpacing(4);
            auto* dup = new QToolButton;
            dup->setText(tr("Duplicate"));
            dup->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            auto* wrap = new QToolButton;
            wrap->setText(tr("Wrap in Panel"));
            wrap->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            auto* del = new QToolButton;
            del->setIcon(app::theme::icon(QStringLiteral("trash")));
            del->setToolTip(tr("Delete widget"));
            connect(dup, &QToolButton::clicked, this, [this] { duplicateWidget(selected_); });
            connect(wrap, &QToolButton::clicked, this, [this] { wrapInPanel(selected_); });
            connect(del, &QToolButton::clicked, this, [this] { removeWidget(selected_); });
            actions->addWidget(dup);
            actions->addWidget(wrap);
            actions->addWidget(del);
            form->addRow(actions);
        }
        propLayout_->addWidget(card);
    }

    // ---- 2. Placement / Geometry Card ----
    if (!selected_.isEmpty()) {
        auto* card = new Section(anchored ? tr("Placement & Anchors") : tr("Layout Size"),
                                 app::theme::icon(QStringLiteral("move")), false);
        auto* form = makeCardForm(card->body());
        if (anchored) {
            const QString path = selected_;
            // Visual 3x3 + Stretch anchor preset grid!
            auto* presetBox = new QWidget;
            auto* grid = new QGridLayout(presetBox);
            grid->setContentsMargins(0, 0, 0, 2);
            grid->setSpacing(3);
            std::vector<QToolButton*> presetButtons;
            for (int i = 0; i < static_cast<int>(std::size(kPresets)); ++i) {
                const AnchorPreset& pr = kPresets[static_cast<std::size_t>(i)];
                auto* b = new QToolButton;
                b->setIcon(anchorPresetIcon(pr.min, pr.max));
                b->setIconSize(QSize(22, 22));
                b->setCheckable(true);
                b->setToolTip(tr("Anchor: %1").arg(tr(pr.label)));
                b->setFixedSize(30, 30);
                connect(b, &QToolButton::clicked, this, [this, path, pr] { setAnchors(path, pr.min, pr.max); });
                // 3x3 point anchors on rows 0..2, stretch presets on rows 3..4
                if (i < 9) {
                    grid->addWidget(b, i / 3, i % 3);
                } else {
                    grid->addWidget(b, 3 + (i - 9) / 3, (i - 9) % 3);
                }
                presetButtons.push_back(b);
            }

            // Preset dropdown (synced with visual grid).
            auto* anchorCombo = new QComboBox;
            anchorCombo->setObjectName(QStringLiteral("uiAnchorPreset"));
            anchorCombo->addItem(tr("Custom"));
            for (const AnchorPreset& p : kPresets) anchorCombo->addItem(tr(p.label));
            auto currentPreset = [this] {
                const UiWidget* w = widgetAt(selected_);
                if (w == nullptr) return 0;
                for (std::size_t i = 0; i < std::size(kPresets); ++i) {
                    if (w->anchorMin == kPresets[i].min && w->anchorMax == kPresets[i].max) return static_cast<int>(i) + 1;
                }
                return 0;
            };
            auto syncPreset = [anchorCombo, presetButtons, currentPreset] {
                const int idx = currentPreset();
                {
                    const QSignalBlocker block(anchorCombo);
                    anchorCombo->setCurrentIndex(idx);
                }
                for (int i = 0; i < static_cast<int>(presetButtons.size()); ++i) {
                    const QSignalBlocker block(presetButtons[static_cast<std::size_t>(i)]);
                    presetButtons[static_cast<std::size_t>(i)]->setChecked(i + 1 == idx);
                }
            };
            syncPreset();
            refreshers_.push_back(syncPreset);
            connect(anchorCombo, &QComboBox::activated, this, [this, path](int index) {
                if (index <= 0 || index > static_cast<int>(std::size(kPresets))) return;
                const AnchorPreset& p = kPresets[static_cast<std::size_t>(index - 1)];
                setAnchors(path, p.min, p.max);
            });

            auto* presetRow = new QHBoxLayout;
            presetRow->setSpacing(8);
            presetRow->addWidget(presetBox, 0, Qt::AlignTop);
            auto* rightCol = new QVBoxLayout;
            rightCol->addWidget(anchorCombo);
            auto* help = new QLabel(tr("Click a tile to pin or stretch without moving the widget."));
            help->setWordWrap(true);
            help->setProperty("muted", true);
            help->setStyleSheet(QStringLiteral("font-size: 8.5pt;"));
            rightCol->addWidget(help);
            rightCol->addStretch(1);
            presetRow->addLayout(rightCol, 1);
            form->addRow(presetRow);

            // Friendly Pos / Size (or Margin) pairs!
            const bool fixedX = selected->anchorMin.x == selected->anchorMax.x;
            const bool fixedY = selected->anchorMin.y == selected->anchorMax.y;
            auto makePair = [&](const QString& labelA, const QString& labelB,
                                std::function<float(const UiWidget&)> getA, std::function<void(UiWidget&, float)> setA,
                                std::function<float(const UiWidget&)> getB, std::function<void(UiWidget&, float)> setB,
                                float minA = -1.0e5f, float minB = -1.0e5f, float step = 1.0f, int decimals = 1) {
                auto* row = new QWidget;
                auto* h = new QHBoxLayout(row);
                h->setContentsMargins(0, 0, 0, 0);
                h->setSpacing(4);
                auto* spinA = makeCompactSpin(minA, 1.0e5f, step, decimals);
                auto* spinB = makeCompactSpin(minB, 1.0e5f, step, decimals);
                auto* lA = new ScrubLabel(labelA, spinA);
                lA->setProperty("muted", true);
                auto* lB = new ScrubLabel(labelB, spinB);
                lB->setProperty("muted", true);
                spinA->setValue(getA(*selected));
                spinB->setValue(getB(*selected));
                connect(spinA, &QDoubleSpinBox::valueChanged, this, [this, setA](double v) {
                    editSelected([&](UiWidget& w) { setA(w, static_cast<float>(v)); });
                });
                connect(spinB, &QDoubleSpinBox::valueChanged, this, [this, setB](double v) {
                    editSelected([&](UiWidget& w) { setB(w, static_cast<float>(v)); });
                });
                refreshers_.push_back([this, spinA, spinB, getA, getB] {
                    const UiWidget* w = widgetAt(selected_);
                    if (w == nullptr) return;
                    if (!widgetHasFocus(spinA)) {
                        const QSignalBlocker b(spinA);
                        spinA->setValue(getA(*w));
                    }
                    if (!widgetHasFocus(spinB)) {
                        const QSignalBlocker b(spinB);
                        spinB->setValue(getB(*w));
                    }
                });
                h->addWidget(lA);
                h->addWidget(spinA, 1);
                h->addWidget(lB);
                h->addWidget(spinB, 1);
                return row;
            };

            if (fixedX) {
                form->addRow(mutedLabel(tr("Horizontal")),
                             makePair(QStringLiteral("X"), QStringLiteral("W"),
                                      [](const UiWidget& w) { return w.offsetMin.x; },
                                      [](UiWidget& w, float x) {
                                          const float width = w.offsetMax.x - w.offsetMin.x;
                                          w.offsetMin.x = x;
                                          w.offsetMax.x = x + width;
                                      },
                                      [](const UiWidget& w) { return w.offsetMax.x - w.offsetMin.x; },
                                      [](UiWidget& w, float width) { w.offsetMax.x = w.offsetMin.x + std::max(width, 1.0f); },
                                      -1.0e5f, 1.0f));
            } else {
                form->addRow(mutedLabel(tr("Margins H")),
                             makePair(QStringLiteral("L"), QStringLiteral("R"),
                                      [](const UiWidget& w) { return w.offsetMin.x; },
                                      [](UiWidget& w, float l) { w.offsetMin.x = l; },
                                      [](const UiWidget& w) { return -w.offsetMax.x; },
                                      [](UiWidget& w, float r) { w.offsetMax.x = -r; }));
            }
            if (fixedY) {
                form->addRow(mutedLabel(tr("Vertical")),
                             makePair(QStringLiteral("Y"), QStringLiteral("H"),
                                      [](const UiWidget& w) { return w.offsetMin.y; },
                                      [](UiWidget& w, float y) {
                                          const float height = w.offsetMax.y - w.offsetMin.y;
                                          w.offsetMin.y = y;
                                          w.offsetMax.y = y + height;
                                      },
                                      [](const UiWidget& w) { return w.offsetMax.y - w.offsetMin.y; },
                                      [](UiWidget& w, float height) { w.offsetMax.y = w.offsetMin.y + std::max(height, 1.0f); },
                                      -1.0e5f, 1.0f));
            } else {
                form->addRow(mutedLabel(tr("Margins V")),
                             makePair(QStringLiteral("T"), QStringLiteral("B"),
                                      [](const UiWidget& w) { return w.offsetMin.y; },
                                      [](UiWidget& w, float t) { w.offsetMin.y = t; },
                                      [](const UiWidget& w) { return -w.offsetMax.y; },
                                      [](UiWidget& w, float b) { w.offsetMax.y = -b; }));
            }

            // Compact Anchor Min / Max rows for fine tuning.
            form->addRow(mutedLabel(tr("Anchor Min")),
                         makePair(QStringLiteral("X"), QStringLiteral("Y"),
                                  [](const UiWidget& w) { return w.anchorMin.x; },
                                  [](UiWidget& w, float v) { w.anchorMin.x = std::clamp(v, 0.0f, 1.0f); },
                                  [](const UiWidget& w) { return w.anchorMin.y; },
                                  [](UiWidget& w, float v) { w.anchorMin.y = std::clamp(v, 0.0f, 1.0f); },
                                  0.0f, 0.0f, 0.05f, 2));
            form->addRow(mutedLabel(tr("Anchor Max")),
                         makePair(QStringLiteral("X"), QStringLiteral("Y"),
                                  [](const UiWidget& w) { return w.anchorMax.x; },
                                  [](UiWidget& w, float v) { w.anchorMax.x = std::clamp(v, 0.0f, 1.0f); },
                                  [](const UiWidget& w) { return w.anchorMax.y; },
                                  [](UiWidget& w, float v) { w.anchorMax.y = std::clamp(v, 0.0f, 1.0f); },
                                  0.0f, 0.0f, 0.05f, 2));
        } else {
            auto* hint = new QLabel(tr("Positioned by parent layout (0 = stretch to fill)."));
            hint->setWordWrap(true);
            hint->setProperty("muted", true);
            form->addRow(hint);
            addField(form, "Width", FieldKind::Float, [](const UiWidget& w) { return FieldValue(w.size.x); },
                     [](UiWidget& w, const FieldValue& v) { w.size.x = std::get<float>(v); }, 0.0f, 1.0e5f, 1.0f);
            addField(form, "Height", FieldKind::Float, [](const UiWidget& w) { return FieldValue(w.size.y); },
                     [](UiWidget& w, const FieldValue& v) { w.size.y = std::get<float>(v); }, 0.0f, 1.0e5f, 1.0f);
        }
        propLayout_->addWidget(card);
    }

    // ---- 3. Appearance & Content Card ----
    {
        auto* card = new Section(tr("Appearance & Content"), app::theme::icon(QStringLiteral("sparkle")), false);
        auto* form = makeCardForm(card->body());
        addField(form, "Color", FieldKind::Color, [](const UiWidget& w) { return FieldValue(glm::vec3(w.color)); },
                 [](UiWidget& w, const FieldValue& v) {
                     const glm::vec3 c = std::get<glm::vec3>(v);
                     w.color = glm::vec4(c, w.color.a);
                 });
        addField(form, "Opacity", FieldKind::Float, [](const UiWidget& w) { return FieldValue(w.color.a); },
                 [](UiWidget& w, const FieldValue& v) { w.color.a = std::get<float>(v); }, 0.0f, 1.0f, 0.05f);

        if (type != UiWidget::Type::Panel && type != UiWidget::Type::Image) {
            addText(form, "Text (@key: localized)", &UiWidget::text);
            addNumber(form, "Font Size", &UiWidget::fontSize, 6.0f, 400.0f, 1.0f);
            addText(form, "Font (.ttf / .otf)", &UiWidget::font, FieldKind::Asset);
        }
        if (type == UiWidget::Type::Label) {
            auto* alignRow = new QWidget;
            auto* h = new QHBoxLayout(alignRow);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(3);
            std::array<QToolButton*, 3> btns{};
            const char* labels[3] = {"Left", "Center", "Right"};
            for (int i = 0; i < 3; ++i) {
                btns[static_cast<std::size_t>(i)] = new QToolButton;
                btns[static_cast<std::size_t>(i)]->setText(tr(labels[i]));
                btns[static_cast<std::size_t>(i)]->setCheckable(true);
                btns[static_cast<std::size_t>(i)]->setChecked(selected->align == i);
                btns[static_cast<std::size_t>(i)]->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
                connect(btns[static_cast<std::size_t>(i)], &QToolButton::clicked, this, [this, i] {
                    editSelected([i](UiWidget& w) { w.align = i; });
                });
                h->addWidget(btns[static_cast<std::size_t>(i)]);
            }
            refreshers_.push_back([this, btns] {
                const UiWidget* w = widgetAt(selected_);
                if (w == nullptr) return;
                for (int i = 0; i < 3; ++i) {
                    const QSignalBlocker b(btns[static_cast<std::size_t>(i)]);
                    btns[static_cast<std::size_t>(i)]->setChecked(w->align == i);
                }
            });
            form->addRow(mutedLabel(tr("Align")), alignRow);
        }
        if (type == UiWidget::Type::Image) addText(form, "Picture", &UiWidget::image, FieldKind::Asset);
        if (type == UiWidget::Type::Checkbox) {
            addField(form, "Checked", FieldKind::Bool, [](const UiWidget& w) { return FieldValue(w.value != 0.0f); },
                     [](UiWidget& w, const FieldValue& v) { w.value = std::get<bool>(v) ? 1.0f : 0.0f; });
        }
        if (type == UiWidget::Type::Slider) {
            addNumber(form, "Value", &UiWidget::value, -1.0e6f, 1.0e6f, 0.05f);
            addNumber(form, "Min", &UiWidget::min, -1.0e6f, 1.0e6f, 0.05f);
            addNumber(form, "Max", &UiWidget::max, -1.0e6f, 1.0e6f, 0.05f);
        }
        propLayout_->addWidget(card);
    }

    // ---- 4. Container Layout Card (Panels) ----
    if (type == UiWidget::Type::Panel) {
        auto* card = new Section(tr("Container Layout"), app::theme::icon(QStringLiteral("grid")), false);
        auto* form = makeCardForm(card->body());
        auto* modeRow = new QWidget;
        auto* mh = new QHBoxLayout(modeRow);
        mh->setContentsMargins(0, 0, 0, 0);
        mh->setSpacing(3);
        const std::array<std::pair<const char*, UiWidget::Layout>, 4> modes = {{
            {"Free", UiWidget::Layout::None},
            {"Col", UiWidget::Layout::Vertical},
            {"Row", UiWidget::Layout::Horizontal},
            {"Grid", UiWidget::Layout::Grid},
        }};
        std::array<QToolButton*, 4> modeBtns{};
        for (int i = 0; i < 4; ++i) {
            modeBtns[static_cast<std::size_t>(i)] = new QToolButton;
            modeBtns[static_cast<std::size_t>(i)]->setText(tr(modes[static_cast<std::size_t>(i)].first));
            modeBtns[static_cast<std::size_t>(i)]->setCheckable(true);
            modeBtns[static_cast<std::size_t>(i)]->setChecked(selected->layout == modes[static_cast<std::size_t>(i)].second);
            modeBtns[static_cast<std::size_t>(i)]->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            connect(modeBtns[static_cast<std::size_t>(i)], &QToolButton::clicked, this,
                    [this, mode = modes[static_cast<std::size_t>(i)].second] {
                        editSelected([mode](UiWidget& w) { w.layout = mode; });
                        rebuildProperties();
                    });
            mh->addWidget(modeBtns[static_cast<std::size_t>(i)]);
        }
        form->addRow(mutedLabel(tr("Layout")), modeRow);

        if (selected->layout == UiWidget::Layout::Grid) {
            addField(form, "Columns", FieldKind::Int, [](const UiWidget& w) { return FieldValue(w.columns); },
                     [](UiWidget& w, const FieldValue& v) { w.columns = std::max(std::get<int>(v), 1); }, 1, 32, 1);
        }
        if (selected->layout != UiWidget::Layout::None) {
            addNumber(form, "Spacing", &UiWidget::spacing, 0.0f, 1000.0f);
        }

        // Compact 4-side padding grid (L, T, R, B).
        auto* padWidget = new QWidget;
        auto* pg = new QGridLayout(padWidget);
        pg->setContentsMargins(0, 0, 0, 0);
        pg->setSpacing(4);
        const char* padNames[4] = {"L", "T", "R", "B"};
        std::array<QDoubleSpinBox*, 4> padSpins{};
        for (int i = 0; i < 4; ++i) {
            padSpins[static_cast<std::size_t>(i)] = makeCompactSpin(0.0f, 2000.0f, 1.0f, 0);
            padSpins[static_cast<std::size_t>(i)]->setValue(selected->padding[i]);
            auto* l = new ScrubLabel(QString::fromLatin1(padNames[i]), padSpins[static_cast<std::size_t>(i)]);
            l->setProperty("muted", true);
            connect(padSpins[static_cast<std::size_t>(i)], &QDoubleSpinBox::valueChanged, this, [this, i](double v) {
                editSelected([i, v](UiWidget& w) { w.padding[i] = static_cast<float>(v); });
            });
            pg->addWidget(l, i / 2, (i % 2) * 2);
            pg->addWidget(padSpins[static_cast<std::size_t>(i)], i / 2, (i % 2) * 2 + 1);
        }
        refreshers_.push_back([this, padSpins] {
            const UiWidget* w = widgetAt(selected_);
            if (w == nullptr) return;
            for (int i = 0; i < 4; ++i) {
                auto* s = padSpins[static_cast<std::size_t>(i)];
                if (!widgetHasFocus(s)) {
                    const QSignalBlocker b(s);
                    s->setValue(w->padding[i]);
                }
            }
        });
        form->addRow(mutedLabel(tr("Padding")), padWidget);
        addFlag(form, "Scroll", &UiWidget::scroll);
        propLayout_->addWidget(card);
    }

    propLayout_->addStretch(1);
}

void UiEditorPanel::setRemoteCursors(std::vector<RemoteUiCursor> cursors) {
    remoteCursors_ = std::move(cursors);
    if (canvas_ != nullptr) canvas_->update();
}

} // namespace lumora::editor
