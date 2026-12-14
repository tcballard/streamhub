// Test-only QPA for Mesa surfaceless EGL. Qt's normal offscreen backend here
// needs GLX for OpenGL. Keep the real QQuickFramebufferObject/libmpv path.
#include <QtGui/private/qeglplatformcontext_p.h>
#include <QtGui/private/qgenericunixeventdispatcher_p.h>
#include <QtGui/private/qgenericunixfontdatabase_p.h>
#include <qpa/qplatformintegrationplugin.h>
#include <qpa/qplatformintegration.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qwindowsysteminterface.h>
#include <qpa/qplatformnativeinterface.h>
#include <QWindow>
#include <chrono>
#include <cstdio>

namespace {
class Screen final : public QPlatformScreen {
public:
    QRect geometry() const override { return {0, 0, 1280, 720}; }
    int depth() const override { return 32; }
    QImage::Format format() const override { return QImage::Format_RGB32; }
};
class Window final : public QPlatformWindow {
public:
    using QPlatformWindow::QPlatformWindow;
    void requestActivateWindow() override { QWindowSystemInterface::handleFocusWindowChanged(window()); }
    void setGeometry(const QRect &rect) override {
        QPlatformWindow::setGeometry(rect);
        QWindowSystemInterface::handleGeometryChange(window(), rect);
    }
    void setVisible(bool visible) override {
        if (visible) {
            if (geometry().isEmpty()) setGeometry({0,0,1280,720});
            requestActivateWindow();
        }
        QPlatformWindow::setVisible(visible);
    }
};
class Context final : public QEGLPlatformContext {
public:
    Context(QOpenGLContext *ctx, EGLDisplay display, EGLConfig config)
        : QEGLPlatformContext(ctx->format(), ctx->shareHandle(), display, &config) {
        EGLint size[] = {EGL_WIDTH, 1280, EGL_HEIGHT, 720, EGL_NONE};
        buffer = eglCreatePbufferSurface(display, config, size);
        if (!buffer) qFatal("EGL pbuffer unavailable");
    }
    void swapBuffers(QPlatformSurface *surface) override {
        QEGLPlatformContext::swapBuffers(surface);
        if (first) {
            first = false;
            using namespace std::chrono;
            auto t = duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
            std::fprintf(stderr, "tvtest-first-swap %lld\n", static_cast<long long>(t));
        }
    }
    ~Context() override { eglDestroySurface(eglDisplay(), buffer); }
    EGLSurface eglSurfaceForPlatformSurface(QPlatformSurface *) override { return buffer; }
private:
    bool first = true;
    EGLSurface buffer;
};
class Integration final : public QPlatformIntegration {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig config = nullptr;
    Screen *screen = new Screen;
    mutable QGenericUnixFontDatabase fonts;
    mutable QPlatformNativeInterface native;
public:
    Integration() {
        EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                          EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                          EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_NONE};
        EGLint count = 0;
        if (!eglInitialize(display, nullptr, nullptr) || !eglChooseConfig(display, attrs, &config, 1, &count) || count != 1)
            qFatal("No surfaceless EGL configuration");
    }
    void initialize() override { QWindowSystemInterface::handleScreenAdded(screen); }
    ~Integration() override {
        QWindowSystemInterface::handleScreenRemoved(screen);
        eglTerminate(display);
    }
    bool hasCapability(Capability cap) const override {
        return cap == OpenGL || (cap != ThreadedOpenGL && QPlatformIntegration::hasCapability(cap));
    }
    QAbstractEventDispatcher *createEventDispatcher() const override { return createUnixEventDispatcher(); }
    QPlatformNativeInterface *nativeInterface() const override { return &native; }
    QPlatformFontDatabase *fontDatabase() const override { return &fonts; }
    QPlatformWindow *createPlatformWindow(QWindow *w) const override { return new Window(w); }
    QPlatformBackingStore *createPlatformBackingStore(QWindow *) const override { return nullptr; }
    QPlatformOpenGLContext *createPlatformOpenGLContext(QOpenGLContext *ctx) const override {
        return new Context(ctx, display, config);
    }
};
}
class Plugin final : public QPlatformIntegrationPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "tvtest.json")
public:
    QPlatformIntegration *create(const QString &key, const QStringList &) override {
        return key == "tvtest" ? new Integration : nullptr;
    }
};
#include "tvtest.moc"
