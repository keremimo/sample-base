// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2027 Markus Sunela
// The host window in Qt 6 (--screen qt): host_panel_layout() in a QGridLayout,
// the screen and the drawn widgets painted with QPainter, the other buttons
// QPushButtons.
#ifdef HOST_SCREEN_QT
#include "drivers/display_host.h"
#include <QApplication>
#include <QCloseEvent>
#include <QFocusEvent>
#include <QGridLayout>
#include <QIcon>
#include <QImage>
#include <QKeyEvent>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QWheelEvent>
#include <QWidget>
#include <algorithm>
#include <clocale>
#include <cstdlib>
#include <stdexcept>
#include <vector>

namespace {

constexpr int w = Screen::width, h = Screen::height;

QColor qcolour(HostColour c) { return QColor::fromRgbF(float(c.r), float(c.g), float(c.b)); }
QString qtext(const std::string& text) { return QString::fromStdString(text); }

class QtPainter : public HostPainter {
public:
    explicit QtPainter(QPainter& p) : p(p) { p.setRenderHint(QPainter::Antialiasing); }
    void circle(double x, double y, double r, HostColour fill) override {
        p.setPen(Qt::NoPen);
        p.setBrush(qcolour(fill));
        p.drawEllipse(QPointF(x, y), r, r);
    }
    void arc(double x, double y, double r, double from, double to, double width, HostColour colour) override {
        const QRectF box(x - r, y - r, 2 * r, 2 * r);
        const double start = -from * 180 / M_PI, sweep = -(to - from) * 180 / M_PI; // Qt turns counter-clockwise
        QPainterPath path;
        path.arcMoveTo(box, start);
        path.arcTo(box, start, sweep);
        p.strokePath(path, QPen(qcolour(colour), width, Qt::SolidLine, Qt::FlatCap));
    }
    void line(double x0, double y0, double x1, double y1, double width, HostColour colour) override {
        p.setPen(QPen(qcolour(colour), width, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(x0, y0), QPointF(x1, y1));
    }
    void rect(double x, double y, double rw, double rh, double radius, HostColour fill) override {
        if (rw <= 0 || rh <= 0) return;
        p.setPen(Qt::NoPen);
        p.setBrush(qcolour(fill));
        p.drawRoundedRect(QRectF(x, y, rw, rh), radius, radius);
    }
    void triangle(double x0, double y0, double x1, double y1, double x2, double y2, HostColour fill) override {
        const QPointF points[] = {{x0, y0}, {x1, y1}, {x2, y2}};
        p.setPen(Qt::NoPen);
        p.setBrush(qcolour(fill));
        p.drawPolygon(points, 3);
    }
    void text(double x, double y, double tw, double th, const std::string& text, double size, HostColour colour) override {
        const QString s = qtext(text);
        QFont font = p.font();
        for (int px = std::max(1, int(size));; --px) {
            font.setPixelSize(px);
            if (QFontMetricsF(font).horizontalAdvance(s) <= tw || px <= 7) break;
        }
        p.setFont(font);
        p.setPen(qcolour(colour));
        p.drawText(QRectF(x, y, tw, th), Qt::AlignCenter, s);
    }
private:
    QPainter& p;
};

class QtHostWindow;

// The app's frame at 4:3, letterboxed in its cell.
class PanelScreen : public QWidget {
public:
    explicit PanelScreen(QtHostWindow& host) : host(host) { setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding); }
protected:
    void paintEvent(QPaintEvent*) override;
private:
    QtHostWindow& host;
};

class DrawnWidget : public QWidget {
public:
    DrawnWidget(HostScreen& host, const HostPanelItem& item) : drawn(host, item) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setCursor(item.kind == HostPanelItem::Kind::Wheel ? Qt::SizeAllCursor : Qt::PointingHandCursor);
        setToolTip(qtext(host_tooltip(item)));
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        QtPainter painter(p);
        drawn.paint(painter, width(), height());
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && drawn.press(e->position().x(), e->position().y(), width(), height())) update();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (drawn.move(e->position().x(), e->position().y(), width(), height())) update();
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && drawn.release()) update();
    }
    void wheelEvent(QWheelEvent* e) override {
        // 120 a notch; a touchpad that gives pixels alone: 40 pixels a notch.
        const double notches = e->angleDelta().isNull() ? e->pixelDelta().y() / 40.0 : e->angleDelta().y() / 120.0;
        if (drawn.scroll(notches)) update();
    }
private:
    HostDrawn drawn;
};

// A panel button's label, fitted to its size (host_fit_label) whenever either changes.
class PanelButton : public QPushButton {
public:
    void set_label(const std::string& text) { label = text; fit(); }
protected:
    void resizeEvent(QResizeEvent* e) override { QPushButton::resizeEvent(e); fit(); }
private:
    void fit() {
        QFont f = font();
        int px = 12;
        const std::string text = host_fit_label(label, width() - 8, height() - 2, [&f](const std::string& line, int size) {
            QFont sized = f;
            sized.setPixelSize(size);
            return QFontMetricsF(sized).horizontalAdvance(qtext(line));
        }, px);
        f.setPixelSize(px);
        setFont(f);
        setText(qtext(text));
    }
    std::string label;
};

class QtHostWindow : public HostWindow {
public:
    ~QtHostWindow() override { stop(); }
    QWidget* make_widget(const HostPanelItem& item);
    void paint_frame(QPainter& p, int width, int height);
private:
    void run_window() override;
    bool post_locked(Task task) override {
        return QMetaObject::invokeMethod(window, [this, task] { run_task(task); }, Qt::QueuedConnection);
    }
    void quit() override { QCoreApplication::exit(0); } // quit() would close the window first, which it may refuse
    void repaint_screen() override { screen->update(); }
    void refresh() override;
    void relabel() override;
    QWidget* window = nullptr;          // while shown
    PanelScreen* screen = nullptr;
    std::vector<QWidget*> drawn;
    struct Button { PanelButton* widget; HostPanelItem item; QString style; };
    std::vector<Button> buttons;
};

void PanelScreen::paintEvent(QPaintEvent*) {
    QPainter p(this);
    host.paint_frame(p, width(), height());
}

void QtHostWindow::paint_frame(QPainter& p, int width, int height) {
    p.fillRect(0, 0, width, height, Qt::black);
    const double scale = std::min(width / double(w), height / double(h));
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    draw_frame([&](const uint8_t* rgb) {
        p.drawImage(QRectF((width - w * scale) / 2, (height - h * scale) / 2, w * scale, h * scale),
                    QImage(rgb, w, h, w * 3, QImage::Format_RGB888));
    });
}

QWidget* QtHostWindow::make_widget(const HostPanelItem& item) {
    using Kind = HostPanelItem::Kind;
    QWidget* widget = nullptr;
    if (item.kind == Kind::Screen) {
        widget = screen = new PanelScreen(*this);
    } else if (item.kind == Kind::Button && item.id != int(SurfaceButton::Stop) && item.id != int(SurfaceButton::Play)) {
        auto* b = new PanelButton;
        b->setToolTip(qtext(host_tooltip(item)));
        b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored); // the cell sizes it, not its text
        const auto id = SurfaceButton(item.id);
        const bool latch = id == SurfaceButton::Shift;
        QObject::connect(b, &QPushButton::pressed, [this, id, latch] { press(id, true, latch); });
        QObject::connect(b, &QPushButton::released, [this, id, latch] { press(id, false, latch); });
        buttons.push_back({b, item, {}});
        widget = b;
    } else {
        widget = new DrawnWidget(*this, item);
        drawn.push_back(widget);
    }
    widget->setFocusPolicy(Qt::NoFocus);
    return widget;
}

void QtHostWindow::refresh() {
    for (auto* widget : drawn) widget->update();
    for (auto& b : buttons) {
        HostColour fill;
        const QString style = host_button_colour(*this, SurfaceButton(b.item.id), fill)
            ? QString("QPushButton { background-color: %1; color: %2; }").arg(qcolour(fill).name(), qcolour(host_ink(fill)).name())
            : QString();
        if (style != b.style) b.widget->setStyleSheet(b.style = style);
    }
}

void QtHostWindow::relabel() {
    for (auto& b : buttons) b.widget->set_label(host_label(b.item, shift_latched(), hints_shown()));
    refresh();
}

class PanelWindow : public QWidget {
public:
    explicit PanelWindow(QtHostWindow& host) : host(host) {
        setWindowTitle(qtext(host.app_name));
        setFocusPolicy(Qt::StrongFocus);
        auto* grid = new QGridLayout(this);
        grid->setContentsMargins(4, 4, 4, 4);
        grid->setSpacing(4);
        const HostPanelItem root = host_panel_layout();
        // Cells alike: QGridLayout has no homogeneous mode.
        for (int c = 0; c < root.cols; ++c) { grid->setColumnStretch(c, 1); grid->setColumnMinimumWidth(c, 8); }
        for (int r = 0; r < root.rows; ++r) { grid->setRowStretch(r, 1); grid->setRowMinimumHeight(r, 16); }
        for (const auto& item : root.children) grid->addWidget(host.make_widget(item), item.y, item.x, item.h, item.w);
    }
protected:
    void keyPressEvent(QKeyEvent* e) override { key(e, true); }
    void keyReleaseEvent(QKeyEvent* e) override { if (!e->isAutoRepeat()) key(e, false); }
    void focusOutEvent(QFocusEvent* e) override { host.release_keys(); QWidget::focusOutEvent(e); }
    void closeEvent(QCloseEvent* e) override {
        if (host.close()) e->ignore();
        else QWidget::closeEvent(e);
    }
private:
    void key(QKeyEvent* e, bool pressed) {
        if (e->nativeScanCode() < 8) return; // no X11 or Wayland keycode
        const bool modified = e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
        host.key(e->nativeScanCode() - 8, pressed, modified);
    }
    QtHostWindow& host;
};

void QtHostWindow::run_window() {
    if (!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY") && !std::getenv("QT_QPA_PLATFORM"))
        throw std::runtime_error("No display (--headless runs without one)"); // QApplication would abort
    std::string arg0 = app_id; // the window class
    int argc = 1;
    char* argv[] = {arg0.data(), nullptr};
    QApplication app(argc, argv);
    std::setlocale(LC_ALL, "C"); // QApplication set the user's locale; the app keeps C, as with GTK (in-process only)
    QGuiApplication::setDesktopFileName(qtext(app_id)); // the Wayland app id
    QIcon icon;
    for (auto png : icons) {
        QPixmap pixmap;
        if (pixmap.loadFromData(reinterpret_cast<const uchar*>(png.data()), uint(png.size()), "PNG")) icon.addPixmap(pixmap);
    }
    QApplication::setWindowIcon(icon);
    PanelWindow made(*this);
    int width = 0, height = 0;
    const QRect work = QGuiApplication::primaryScreen() ? QGuiApplication::primaryScreen()->availableGeometry() : QRect();
    host_window_size(work.width(), work.height(), width, height);
    made.resize(width, height);
    made.show();
    relabel();
    window = &made;
    Shown shown(*this);
    app.exec();
}

} // namespace

std::unique_ptr<HostWindow> make_qt() { return std::make_unique<QtHostWindow>(); }
#endif // HOST_SCREEN_QT
