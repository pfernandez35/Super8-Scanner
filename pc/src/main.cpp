#include "MainWindow.h"

#ifdef HAVE_CRSDK
#include "SonyCamera.h"
#endif

#include <QApplication>
#include <QDir>
#include <QMessageBox>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("Super8Scanner");
    QApplication::setApplicationName("Super8Scanner");

#ifdef HAVE_CRSDK
    // Same working directory as the SDK's RemoteCli sample: the executable's folder
    QDir::setCurrent(QCoreApplication::applicationDirPath());
    QString error;
    const bool sdkReady = SonyCamera::initSdk(&error);
    if (!sdkReady)
        QMessageBox::warning(nullptr, "Super 8 Scanner", error);
#endif

    int result = 0;
    {
        MainWindow window;
        window.show();
        result = app.exec();
    }   // cameras are closed in ~MainWindow, before the SDK is released

#ifdef HAVE_CRSDK
    if (sdkReady) SonyCamera::releaseSdk();
#endif
    return result;
}
