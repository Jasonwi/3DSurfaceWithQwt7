#include <QApplication>
#include <QDockWidget>
#include <QSurfaceFormat>

#include "MainWindow.h"
#include "../../common/qwt_example_screenshot.h"

int main(int argc, char* argv[])
{
    // Set high-DPI attributes for sharp rendering
    QSurfaceFormat format;
#ifdef Q_OS_MACOS
    // The surface shaders use GLSL 330, which needs a core context on macOS.
    format.setVersion(4, 1);
    format.setProfile(QSurfaceFormat::CoreProfile);
#endif
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    format.setSamples(4); // 4x MSAA for smooth edges
    QSurfaceFormat::setDefaultFormat(format);

    QApplication app(argc, argv);
    MainWindow w;
    if (argc > 1 && !QString::fromLocal8Bit(argv[1]).startsWith("-")) w.importCsv(QString::fromLocal8Bit(argv[1]));
    w.show();

    // Screenshot variant without the settings dock: the plain 3D view,
    // matching the landscape layout of the historical simpleplot3D image
    QwtExampleScreenshot::addVariant( "plot", [&w]() {
        const QList<QDockWidget*> docks = w.findChildren<QDockWidget*>();
        for ( QDockWidget* dock : docks )
            dock->hide();
    } );

    QwtExampleScreenshot::start( &w );

    return app.exec();
}
