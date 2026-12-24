#pragma once

#include "editor_qt/logic/properties.h"

#include <QWidget>

#include <functional>
#include <string>
#include <vector>

namespace gmx::editor
{
	class SearchField;

	/// Choices under a widget, fewer with each letter typed. What's typed can be picked too
	class ChoiceList : public QWidget
	{
	public:
		ChoiceList(QWidget& under, std::vector<Choice> choices, const std::string& now, std::function<void(const std::string&)> picked);

	protected:
		void paintEvent(QPaintEvent*) override;
		bool eventFilter(QObject* watched, QEvent* event) override;

	private:
		class Rows;

		void Filter();
		void Pick();

		std::vector<Choice> choices_;
		std::string now_;
		std::function<void(const std::string&)> picked_;
		SearchField* search_;
		Rows* rows_;
	};
}
