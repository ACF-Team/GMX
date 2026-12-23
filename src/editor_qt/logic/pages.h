#pragma once

#include "editor_qt/logic/properties.h"
#include "editor_qt/logic/editor.h"

#include <optional>
#include <string>
#include <vector>

namespace gmx::editor
{
	/// The Properties editor's tabs
	enum class Tab
	{
		Object,
		Entity,
		Connections,
		Material,
		Terrain,
	};

	struct TabInfo
	{
		Tab tab;
		const char* icon;
		const char* name;
	};
	/// The ones the active object has something in
	std::vector<TabInfo> TabsFor(const Editor& editor);

	/// What a tab shows
	struct Page
	{
		std::string icon;
		std::string title;
		std::vector<PropertyRow> top;
		PropertyPanels panels;
	};
	Page PageFor(Editor& editor, Tab tab);

	/// The sidebar's Item, Tool and View
	PropertyPanels SidebarPanels(Editor& editor, ViewState& view, int tab);
	/// The last operation's settings. Nothing once something else was done
	std::optional<PropertyPanel> LastOperation(Editor& editor);

	/// The middle of the selected parts of an object's mesh, in the world
	math::Vector3d MedianOf(const Object& object, const MeshParts& parts);

	/// The icon an object has in lists
	std::string IconOf(const Object& object);
	/// Its classname, or what kind of shape it is
	std::string TypeOf(const Object& object);
	/// Its name, or else its type
	std::string TitleOf(const Object& object);
	/// "Warehouse | Roll-up door"
	std::string PathOf(const Editor& editor, const Object& object);
	/// What the status bar has at its right
	std::vector<std::string> StatusOf(const Editor& editor);
}
