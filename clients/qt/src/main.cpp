#include "core/localizer.h"
#include "core/preferences.h"
#include "shell/mainwindow.h"
#include "shell/settingsmenu.h"
#include "ui/theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>

#ifdef HAVE_BREEZE_ICONS
#include <BreezeIcons>
#endif

using namespace Qt::StringLiterals;

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(u"sdsman-qt"_s);
    QApplication::setApplicationVersion(QStringLiteral(APP_VERSION));
    QGuiApplication::setDesktopFileName(u"sdsman-qt"_s);
    // The window hides while the session is locked, which is not the end of the program.
    QApplication::setQuitOnLastWindowClosed(false);
#ifdef HAVE_BREEZE_ICONS
    BreezeIcons::initIcons(); // for desktops without them; the theme of the desktop goes first
#endif
    QApplication::setWindowIcon(QIcon::fromTheme(u"sdsman-qt"_s, QIcon(u":/data/sdsman-qt-256.png"_s)));

    QCommandLineParser parser;
    parser.setApplicationDescription(u"Manages a DISMTools System Deployment Services server."_s);
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption server(u"server"_s, u"Address of the server to sign in to."_s, u"host[:port]"_s);
    parser.addOption(server);
    parser.process(app);

    Preferences preferences;
    preferences.load();
    if (parser.isSet(server))
        preferences.serverAddress = parser.value(server);
    SettingsMenu::applyLanguage(preferences);
    Theme::applyColorMode(preferences.colorMode);
    MainWindow window(preferences);
    window.showSignIn();
    return QApplication::exec();
}
