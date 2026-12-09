// Shows a file in the w+ editor widget, without the rest of w+.
//   editor_demo [file] [--smoke]
// --smoke opens the file, prints a line and exits (used to check the libraries).

#include <core/Document.h>
#include <editor/EditorView.h>

#include <QApplication>
#include <QTimer>

#include <cstdio>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    const QStringList arguments = app.arguments().mid(1);
    const bool smoke = arguments.contains(QStringLiteral("--smoke"));

    wplus::Document document;
    for (const QString &argument : arguments) {
        if (!argument.startsWith(QLatin1String("--")))
            document.load(argument);
    }

    wplus::EditorView view(&document);
    wplus::EditorSettings settings = view.settings();
    settings.wrapMode = wplus::WrapMode::WindowWidth;
    view.setSettings(settings);
    view.resize(900, 600);
    view.setWindowTitle(QStringLiteral("w+ editor widget demo"));
    view.show();

    if (smoke) {
        std::printf("editor_demo: %lld lines, encoding %s\n", static_cast<long long>(document.lineCount()),
                    qPrintable(wplus::encodingName(document.encoding())));
        QTimer::singleShot(0, &app, &QApplication::quit);
    }
    return app.exec();
}
