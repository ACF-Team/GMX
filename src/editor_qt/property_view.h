#pragma once

#include "editor_qt/logic/properties.h"

#include <QWidget>

#include <map>
#include <string>
#include <vector>

class QVBoxLayout;

namespace gmx::editor
{
	class Field;

	/// Text that ends in dots when there's no room
	class Label : public QWidget
	{
	public:
		Label(QWidget* parent, QString text, Qt::Alignment align = Qt::AlignLeft, bool heading = false);

		void SetText(const QString& text);
		QSize sizeHint() const override;

	protected:
		void paintEvent(QPaintEvent*) override;

	private:
		QString text_;
		Qt::Alignment align_;
		bool heading_;
	};

	/// Draws described panels, whatever they're of
	class PropertyView : public QWidget
	{
	public:
		/// Boxed ones have a background each
		PropertyView(QWidget* parent, bool boxed, int labelWidth);

		/// Only makes fields again when there are others to show
		void Show(std::vector<PropertyRow> top, PropertyPanels panels);
		/// Opens and closes a panel
		void SetOpen(const std::string& panel, bool open);
		std::function<void()> resized;

	protected:
		void resizeEvent(QResizeEvent*) override;

	private:
		class Heading;
		class Lines;
		struct Row
		{
			std::vector<Field*> fields;
			Lines* lines = nullptr;
		};

		void Make();
		/// Never more than half, the fields need the rest
		int LabelWidth() const;
		void MakeRow(QVBoxLayout& layout, QWidget* parent, const PropertyRow& row, bool first, Row& made);
		bool IsOpen(const PropertyPanel& panel) const;

		bool boxed_;
		int labelWidth_;
		PropertyPanels given_;
		PropertyPanels shown_;
		std::map<std::string, bool> open_;
		std::vector<std::vector<Row>> rows_;
		std::vector<Heading*> headings_;
		std::vector<Label*> labels_;
		QWidget* body_ = nullptr;
	};
}
