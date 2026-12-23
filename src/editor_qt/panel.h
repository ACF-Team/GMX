#pragma once

#include "editor_qt/application.h"

#include <QWidget>

#include <string>
#include <string_view>
#include <vector>

namespace gmx::editor
{
	class Button;

	/// What an area shows
	class Panel : public QWidget
	{
	public:
		Panel(Application& app, AreaHost& host, int area);
		~Panel() override;

		/// Kept between runs, and by copies of it
		virtual std::string State() const { return {}; }
		virtual void Tell(Editor::What what) = 0;
		/// Keymaps that work over it, the first one first
		virtual std::vector<std::string_view> Places() const;
		/// Splitting, maximizing and closing it
		void OpenAreaMenu(const QPoint& global);

		Application& app;
		AreaHost& host;
		const int area;

	protected:
		/// The one that changes what kind of panel it is
		Button* KindButton(QWidget* parent);
		void enterEvent(QEnterEvent*) override;
	};

	struct PanelKind
	{
		const char* kind;
		const char* name;
		const char* icon;
		Panel* (*make)(Application& app, AreaHost& host, int area, const std::string& state);
	};
	const std::vector<PanelKind>& PanelKinds();
	/// Null for none
	const PanelKind* KindOf(std::string_view kind);

	/// The strip at the top of a panel, a button and fields beside each other. Its parent is the panel
	class HeaderStrip : public QWidget
	{
	public:
		explicit HeaderStrip(QWidget* parent);
		void Add(QWidget* widget, int stretch = 0);

	protected:
		void paintEvent(QPaintEvent*) override;
		void contextMenuEvent(QContextMenuEvent*) override;
	};

	/// Fills a menu with commands, their keys and whether they can run
	void FillMenu(class QMenu& menu, Application& app, const Menu& items);
	/// An item with a check when it's on
	class QAction* AddCheck(class QMenu& menu, const QString& text, bool on);
	/// Clicking a check leaves the menu open, for ones where several are changed
	void StayOpen(class QMenu& menu);
	QString KeyTextOf(const Application& app, std::string_view command);
	/// A button that runs a command, with its icon and tip
	Button* CommandButton(QWidget* parent, Application& app, const std::string& command, bool flat);
}
