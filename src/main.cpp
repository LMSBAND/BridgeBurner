#include "mainwindow.h"
#include "widgets.h"

#include <QApplication>
#include <QDir>
#include <QLockFile>
#include <QMessageBox>
#include <QIcon>

#include <cstdio>
#include <cstring>

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--version")) {
            std::printf("bridgeburner %s\n", BB_VERSION);
            return 0;
        }
    }
#ifdef Q_OS_MAC
    // Started from the Finder, a program is given a bare PATH: add where Homebrew
    // and MacPorts put ffmpeg, darktable and GIMP.
    qputenv("PATH", qgetenv("PATH") + ":/opt/homebrew/bin:/usr/local/bin:/opt/local/bin");
#endif
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("bridgeburner");
    QCoreApplication::setApplicationName("bridgeburner");
    QCoreApplication::setApplicationVersion(BB_VERSION);
    QGuiApplication::setApplicationDisplayName("Bridge Burner");
    QGuiApplication::setDesktopFileName("bridgeburner");
    bb::initResources();
    QApplication::setWindowIcon(QIcon(":/icon-512.png"));

    // One Bridge Burner at a time: two would write the same projects' records over each other
    // (and fight over a control surface). The lock is let go when this one ends, or by itself if it dies.
    QLockFile one(QDir::tempPath() + "/bridgeburner-" + qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME")) + ".lock");
    one.setStaleLockTime(0);
    if (!one.tryLock(200)) {
        QMessageBox::information(nullptr, QObject::tr("Bridge Burner"), QObject::tr("Bridge Burner is open already."));
        return 0;
    }
    bb::MainWindow window;
    window.show();
    const QStringList args = app.arguments();
    if (args.size() > 1 && !args[1].startsWith('-'))
        window.openProject(args[1]);        // a project's folder
    return app.exec();
}
