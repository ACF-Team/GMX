#pragma once

#include "editor_qt/logic/properties.h"
#include "editor_qt/logic/theme.h"

#include <QWidget>

#include <map>
#include <string>
#include <vector>

class QBoxLayout;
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
		void SetAlign(Qt::Alignment align) { align_ = align; }
		QSize sizeHint() const override;

	protected:
		void paintEvent(QPaintEvent*) override;
		void enterEvent(QEnterEvent*) override;
		void leaveEvent(QEvent*) override;

	private:
		QString text_;
		Qt::Alignment align_;
		bool heading_;
		Color color_;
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
		/// The labels get as much room as the longest one wants
		bool wholeLabels = false;
		/// Another line of a list is picked. at is where it and its fields are
		std::function<void(const QRect& at)> picked;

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

		void Make(const PropertyPanels& before);
		void AddField(Row& row, QWidget* parent, const Property& property);
		/// Labels get narrower, then go above their fields
		void Fit();
		/// A closed panel opens for what's added to it
		std::function<void()> Adder(const PropertyPanel& panel);
		void MakeRow(QVBoxLayout& layout, QWidget* parent, const PropertyRow& row, bool first, Row& made);
		bool IsOpen(const PropertyPanel& panel) const;
		/// As Blender's Tab, around to the first one after the last
		void TypeNext(Field& from, bool back);
		void ShowPicked(const PropertyPanels& before);

		bool boxed_;
		int labelWidth_;
		PropertyPanels given_;
		PropertyPanels shown_;
		std::map<std::string, bool> open_;
		std::vector<std::vector<Row>> rows_;
		std::vector<Heading*> headings_;
		struct Labelled
		{
			QBoxLayout* layout = nullptr;
			Label* label = nullptr;
		};
		std::vector<Labelled> lines_;
		QWidget* body_ = nullptr;
	};
}
