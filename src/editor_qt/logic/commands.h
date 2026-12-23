#pragma once

#include "editor_qt/logic/keys.h"

#include <deque>
#include <functional>
#include <initializer_list>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace gmx::editor
{
	/// Something the editor can do. Menus, buttons and keys all run these
	struct Command
	{
		/// "object.hide"
		std::string id;
		std::string text;
		/// Where its keys work, as Blender's keymaps are named: "Window", "3D View", "Object Mode"
		std::string place;
		/// The default ones
		Keys keys;
		std::string icon;
		std::function<void()> run;
		/// None for always
		std::function<bool()> canRun;
		/// For one that's switched on and off
		std::function<bool()> isOn;
		/// Runs again while its key is held
		bool repeats = false;
	};

	class Commands
	{
	public:
		/// In place of the one with its id
		Command& Add(Command command);
		/// Null for none
		const Command* Find(std::string_view id) const;
		bool CanRun(std::string_view id) const;
		bool IsOn(std::string_view id) const;
		/// False when it can't
		bool Run(std::string_view id) const;
		/// In the order they were added
		const std::deque<Command>& All() const { return commands_; }

	private:
		std::deque<Command> commands_;
		std::unordered_map<std::string, std::size_t> places_;
	};

	/// The commands' keys, with the user's own in place of the default ones
	class Keymap
	{
	public:
		explicit Keymap(const Commands& commands) : commands_(commands) {}

		const Keys& Of(std::string_view id) const;
		void Set(std::string_view id, Keys keys);
		void Reset(std::string_view id);
		bool Changed(std::string_view id) const { return own_.contains(id); }
		/// The first command that can run in the first place that has one. Null for none
		const Command* Find(const Key& key, std::span<const std::string_view> places) const;
		/// Whether it's a command's there, one that can run or not
		bool Has(const Key& key, std::span<const std::string_view> places) const;
		/// Other commands with that key where this one works
		std::vector<const Command*> Clashes(std::string_view id, const Key& key) const;

		/// Only the user's own, a line a command
		std::string Text() const;
		void Read(std::string_view text);

	private:
		const Commands& commands_;
		std::map<std::string, Keys, std::less<>> own_;
	};

	/// A command, a menu in a menu, or a line between them
	struct MenuItem
	{
		std::string command;
		std::string text;
		std::vector<MenuItem> items;
		/// For one that's neither a command nor a menu
		std::function<void()> run = {};

		bool IsLine() const { return command.empty() && text.empty(); }
	};
	using Menu = std::vector<MenuItem>;
}
