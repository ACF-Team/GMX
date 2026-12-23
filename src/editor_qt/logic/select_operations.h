#pragma once

#include "editor_qt/logic/operation.h"
#include "editor_qt/logic/select_parts.h"
#include "editor_qt/logic/select_view.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace gmx::editor
{
	/// What an area of a view has, selected on what a stage had
	Selection SelectObjects(const Editor& editor, const Selection& before, const std::vector<ObjectPtr>& found, SelectHow how);
	MeshParts SelectParts(const Editor& editor, const MeshParts& before, const ViewState& view, const SelectArea& area, SelectHow how);

	/// A box dragged over a view. One that waits starts where the mouse is pressed first
	class BoxSelectOperation : public Operation
	{
	public:
		explicit BoxSelectOperation(bool waits = false) : waits_(waits) {}

		std::string Name() const override { return "Box Select"; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Wraps() const override { return false; }

	private:
		Pointer from_;
		Pointer to_;
		OperationInput::Button button_ = OperationInput::Button::Left;
		SelectHow how_ = SelectHow::Set;
		bool waits_ = false;
		/// Space is held
		bool moves_ = false;
	};

	class LassoSelectOperation : public Operation
	{
	public:
		/// Without one it's being dragged already, and adds, or takes away with Shift
		explicit LassoSelectOperation(std::optional<SelectHow> how = std::nullopt) : how_(how.value_or(SelectHow::Set)), waits_(how.has_value()) {}

		std::string Name() const override { return "Lasso Select"; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Wraps() const override { return false; }

	private:
		std::vector<SelectArea::Point> points_;
		Pointer last_;
		SelectHow how_;
		bool waits_;
		bool moves_ = false;
	};

	/// Paints with a circle until it's ended
	class CircleSelectOperation : public Operation
	{
	public:
		explicit CircleSelectOperation(std::shared_ptr<double> radius) : radius_(std::move(radius)) {}

		std::string Name() const override { return "Circle Select"; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Wraps() const override { return false; }

	private:
		void Paint(const Editor& editor, const Pointer& from, const Pointer& to);

		std::shared_ptr<double> radius_;
		Pointer at_;
		OperationInput::Button button_ = OperationInput::Button::None;
		SelectHow how_ = SelectHow::Add;
		MeshPartsPtr parts_;
		std::optional<Selection> selection_;
	};

	/// A setting of an operation that has only plain ones
	struct SelectSetting
	{
		std::string label;
		Property property;
	};
	SelectSetting CheckSetting(std::string label, bool value);
	SelectSetting NumberSetting(std::string label, double value, double min, double max, double step, std::string unit = {});
	SelectSetting ChoiceSetting(std::string label, std::string value, std::vector<Choice> choices);

	/// Something that's done at once, by its settings
	class SettingsOperation : public Operation
	{
	public:
		class Values
		{
		public:
			explicit Values(const std::vector<SelectSetting>& all) : all_(all) {}
			bool Is(std::size_t i) const { return std::get<bool>(all_[i].property.value); }
			double Number(std::size_t i) const { return std::get<double>(all_[i].property.value); }
			const std::string& Text(std::size_t i) const { return std::get<std::string>(all_[i].property.value); }

		private:
			const std::vector<SelectSetting>& all_;
		};
		using Fn = std::function<void(Stage& stage, const Values& values)>;

		SettingsOperation(std::string name, std::vector<SelectSetting> settings, Fn fn) : name_(std::move(name)), settings_(std::move(settings)), fn_(std::move(fn)) {}

		std::string Name() const override { return name_; }
		void Do(Stage& stage, bool) override { fn_(stage, Values(settings_)); }
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

	private:
		std::string name_;
		std::vector<SelectSetting> settings_;
		Fn fn_;
	};
}
