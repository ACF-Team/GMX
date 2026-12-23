#include "editor_qt/logic/commands.h"

#include <algorithm>

namespace gmx::editor
{
	Command& Commands::Add(Command command)
	{
		auto [place, added] = places_.try_emplace(command.id, commands_.size());
		if (added)
			return commands_.emplace_back(std::move(command));
		return commands_[place->second] = std::move(command);
	}

	const Command* Commands::Find(std::string_view id) const
	{
		auto place = places_.find(std::string(id));
		return place != places_.end() ? &commands_[place->second] : nullptr;
	}

	bool Commands::CanRun(std::string_view id) const
	{
		auto* command = Find(id);
		return command && command->run && (!command->canRun || command->canRun());
	}

	bool Commands::IsOn(std::string_view id) const
	{
		auto* command = Find(id);
		return command && command->isOn && command->isOn();
	}

	bool Commands::Run(std::string_view id) const
	{
		if (!CanRun(id))
			return false;
		Find(id)->run();
		return true;
	}

	const Keys& Keymap::Of(std::string_view id) const
	{
		static const Keys none;
		if (auto own = own_.find(id); own != own_.end())
			return own->second;
		auto* command = commands_.Find(id);
		return command ? command->keys : none;
	}

	void Keymap::Set(std::string_view id, Keys keys)
	{
		auto* command = commands_.Find(id);
		if (command && command->keys == keys)
			Reset(id);
		else
			own_.insert_or_assign(std::string(id), std::move(keys));
	}

	void Keymap::Reset(std::string_view id)
	{
		if (auto own = own_.find(id); own != own_.end())
			own_.erase(own);
	}

	const Command* Keymap::Find(const Key& key, std::span<const std::string_view> places) const
	{
		for (auto place : places)
		{
			for (const auto& command : commands_.All())
			{
				if (command.place != place)
					continue;
				for (const auto& has : Of(command.id))
				{
					if (has == key && commands_.CanRun(command.id))
						return &command;
				}
			}
		}
		return nullptr;
	}

	bool Keymap::Has(const Key& key, std::span<const std::string_view> places) const
	{
		return std::ranges::any_of(commands_.All(), [&](const Command& command) {
			return std::ranges::find(places, command.place) != places.end() && std::ranges::find(Of(command.id), key) != Of(command.id).end();
		});
	}

	std::vector<const Command*> Keymap::Clashes(std::string_view id, const Key& key) const
	{
		std::vector<const Command*> found;
		const auto* command = commands_.Find(id);
		if (!command)
			return found;
		// never over the same panel, never in the same mode, or a brush's come first
		constexpr std::pair<std::string_view, std::string_view> apart[] = {{"Outliner", "3D View"}, {"Outliner", "Mesh"}, {"Object Mode", "Mesh"}, {"Sculpt", "Outliner"},
			{"Sculpt", "Object Mode"}, {"Sculpt", "Mesh"}, {"Sculpt", "3D View"}, {"Sculpt", "Window"}, {"Terrain", "Outliner"}, {"Terrain", "Object Mode"}, {"Terrain", "Mesh"},
			{"Terrain", "Sculpt"}, {"Terrain", "3D View"}, {"Terrain", "Window"}};
		for (const auto& other : commands_.All())
		{
			const bool meet = std::ranges::none_of(apart, [&](const auto& pair) {
				return (command->place == pair.first && other.place == pair.second) || (command->place == pair.second && other.place == pair.first);
			});
			if (other.id != id && meet && std::ranges::find(Of(other.id), key) != Of(other.id).end())
				found.push_back(&other);
		}
		return found;
	}

	std::string Keymap::Text() const
	{
		std::string text;
		for (const auto& [id, keys] : own_)
			text += id + "=" + KeysText(keys) + "\n";
		return text;
	}

	void Keymap::Read(std::string_view text)
	{
		own_.clear();
		while (!text.empty())
		{
			auto line = text.substr(0, text.find('\n'));
			text.remove_prefix(std::min(text.size(), line.size() + 1));
			if (auto equals = line.find('='); equals != line.npos)
				own_.insert_or_assign(std::string(line.substr(0, equals)), ParseKeys(line.substr(equals + 1)));
		}
	}
}
