#include "editor_qt/application.h"
#include "editor_qt/logic/sample.h"
#include "editor_qt/widgets.h"
#include "editor_qt/windows.h"

#include <QApplication>
#include <QStandardPaths>

#include <cstdlib>

int main(int argc, char** argv)
{
	QApplication qt(argc, argv);
	QApplication::setApplicationName("gmx_editor");
	QApplication::setOrganizationName("GMX");
	QApplication::setStyle("Fusion");
	gmx::editor::Application app(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));

	// gmx_editor [map], or -sample [crates] for a made up one
	const auto arguments = QApplication::arguments();
	app.background = arguments.contains("-background");
	if (app.background)
		gmx::editor::LeaveMouse();
	if (const auto sample = arguments.indexOf("-sample"); sample >= 0)
		gmx::editor::OpenSample(app.editor, arguments.value(sample + 1).toULongLong());
	else
	{
		app.FindContent();
		if (arguments.size() > 1 && !arguments[1].startsWith('-'))
			app.OpenMap(arguments[1].toStdU16String());
	}
	// -lines draws the views without the game
	if (!arguments.contains("-lines"))
		app.UseGame();
	app.Show(app.Main());
	const int code = QApplication::exec();
	app.CloseFiles();
	// freeing a big map takes longer than anyone waits
	std::_Exit(code);
}
