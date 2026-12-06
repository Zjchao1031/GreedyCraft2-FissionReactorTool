#include "MainWindow.h"

#include <QApplication>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("fission_reactor_tool");
    QApplication::setApplicationDisplayName(QString::fromUtf8("裂变反应堆工具"));

    MainWindow window;
    window.show();
    return app.exec();
}
