#include "editor_qt/property_view.h"

#include "editor_qt/look.h"
#include "editor_qt/swatch.h"
#include "editor_qt/widgets.h"

#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QVBoxLayout>

#include <algorithm>
#include <optional>
#include <utility>

namespace gmx::editor
{
	Label::Label(QWidget* parent, QString text, Qt::Alignment align, bool heading) : QWidget(parent), text_(std::move(text)), align_(align), heading_(heading), color_(align == Qt::AlignRight ? Color::Label : Color::Text)
	{
		setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
	}

	void Label::SetText(const QString& text)
	{
		if (text == text_)
			return;
		text_ = text;
		updateGeometry();
		update();
	}

	QSize Label::sizeHint() const
	{
		return {Look::Get().TextWidth(text_, heading_) + 1, Look::Get().Px(18)};
	}

	void Label::enterEvent(QEnterEvent*)
	{
		if (sizeHint().width() > width())
			ShowTip({mapToGlobal(QPoint()), size()}, text_, {});
	}

	void Label::leaveEvent(QEvent*)
	{
		HideTip();
	}

	void Label::paintEvent(QPaintEvent*)
	{
		QPainter painter(this);
		Look::Get().Text(painter, rect(), text_, Look::Get()(color_), align_, heading_);
	}

	/// A panel's name with its arrow and plus
	class PropertyView::Heading : public QWidget
	{
	public:
		Heading(QWidget* parent, QString name, bool open, int height) : QWidget(parent), name_(std::move(name)), open_(open) { setFixedHeight(height); }

		std::function<void()> toggle;
		std::function<void()> add;
		std::function<void()> remove;

	protected:
		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(this);
			const int icon = look.Px(16), top = (height() - icon) / 2, minus = remove ? look.Px(28) : 0;
			look.Icon(painter, open_ ? "down" : "right", QRect(0, top, icon, icon), look(Color::Text));
			look.Text(painter, rect().adjusted(icon + look.Px(6), 0, add ? -icon - minus : 0, 0), name_, look(Color::Text), Qt::AlignLeft, true);
			if (add)
				look.Icon(painter, "plus", QRect(width() - icon - minus, top, icon, icon), look(Color::Text));
			if (remove)
				look.Icon(painter, "minus", QRect(width() - icon, top, icon, icon), look(Color::Text));
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			if (event->button() != Qt::LeftButton)
				return;
			const auto& look = Look::Get();
			const double x = width() - event->position().x();
			const int minus = remove ? look.Px(28) : 0;
			auto run = remove && x < look.Px(22) ? remove : add && x < look.Px(22) + minus ? add : toggle;
			run();
		}

	private:
		QString name_;
		bool open_;
	};

	/// Lines of text in columns, or of a picture and a name
	class PropertyView::Lines : public QWidget
	{
	public:
		Lines(QWidget* parent, const PropertyRow& row) : QWidget(parent)
		{
			setMouseTracking(true);
			Set(row);
		}

		void Set(const PropertyRow& row)
		{
			row_ = row;
			setFixedHeight(static_cast<int>(row.lines.size()) * LineHeight() + (row.pictures ? 2 : 0));
			update();
		}

		int LineHeight() const { return Look::Get().Px(row_.pictures ? 34 : 24); }

		/// Where each column starts and how wide it is: spread out when there's room, else the widest ones give
		std::vector<std::pair<int, int>> Columns(int width) const
		{
			std::vector<int> wide;
			for (const auto& texts : row_.lines)
			{
				wide.resize(std::max(wide.size(), texts.size()));
				for (std::size_t i = 0; i < texts.size(); ++i)
					wide[i] = std::max(wide[i], Look::Get().TextWidth(Q(texts[i])) + 1);
			}
			if (wide.empty())
				return {};
			const int gaps = static_cast<int>(wide.size()) - 1;
			int gap = Look::Get().Px(8), taken = 0;
			for (int each : wide)
				taken += each;
			for (int over = taken + gap * gaps - width; over > 0 && taken > 0;)
			{
				auto& widest = *std::ranges::max_element(wide);
				const int by = std::min({over, widest, std::max(1, over / static_cast<int>(wide.size()))});
				widest -= by;
				taken -= by;
				over -= by;
			}
			if (gaps > 0)
				gap = std::max(gap, (width - taken) / gaps);
			std::vector<std::pair<int, int>> columns;
			int x = 0;
			for (int each : wide)
			{
				columns.emplace_back(x, each);
				x += each + gap;
			}
			if (gaps > 0)
				columns.back().first = std::max(columns.back().first, width - columns.back().second);
			return columns;
		}

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(this);
			painter.fillRect(rect(), look(Color::Line));
			const int count = static_cast<int>(row_.lines.size());
			const auto columns = Columns(Room());
			for (int i = 0; i < count; ++i)
			{
				const bool on = i == row_.picked;
				QRect line(1, i * LineHeight() + 1, width() - 2, LineHeight() - 1);
				if (row_.pictures)
					line.setHeight(LineHeight());
				painter.fillRect(line, look(on ? Color::Selected : Color::Field));
				const auto color = look(on ? Color::SelectedText : Color::Text);
				const auto& texts = row_.lines[static_cast<std::size_t>(i)];
				if (row_.pictures)
				{
					const int size = look.Px(26);
					DrawMaterial(painter, {line.x() + look.Px(4), line.y() + (line.height() - size) / 2, size, size}, texts[0]);
					look.Text(painter, line.adjusted(look.Px(36), 0, -look.Px(8), 0), Q(texts.back()), color);
					continue;
				}
				line.adjust(look.Px(8), 0, -look.Px(8), 0);
				if (static_cast<std::size_t>(i) < row_.icons.size())
				{
					const int size = look.Px(16);
					look.Icon(painter, Q(row_.icons[static_cast<std::size_t>(i)]), QRect(line.x(), line.y() + (line.height() - size) / 2, size, size), color);
					line.adjust(look.Px(21), 0, 0, 0);
				}
				for (std::size_t column = 0; column < texts.size() && column < columns.size(); ++column)
				{
					const auto [from, room] = columns[column];
					look.Text(painter, {line.x() + from, line.y(), room, line.height()}, Q(texts[column]), color, column > 0 && column + 1 == texts.size() ? Qt::AlignRight : Qt::AlignLeft);
				}
				if (static_cast<std::size_t>(i) < row_.eyes.size())
				{
					const int size = look.Px(16);
					look.Icon(painter, row_.eyes[static_cast<std::size_t>(i)] ? "eye" : "hidden", QRect(width() - look.Px(8) - size, line.y() + (line.height() - size) / 2, size, size), color);
				}
			}
			// where a dragged one would go
			if (dragged_ >= 0 && to_ != dragged_)
				painter.fillRect(0, (to_ + (to_ > dragged_ ? 1 : 0)) * LineHeight() - look.Px(1), width(), look.Px(2), look(Color::Selected));
			if (!row_.pictures)
				painter.fillRect(0, height() - 1, width(), 1, look(Color::Line));
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			const int line = static_cast<int>(event->position().y()) / LineHeight();
			if (event->button() != Qt::LeftButton || line < 0 || line >= static_cast<int>(row_.lines.size()))
				return;
			auto look = row_.look;
			if (look && static_cast<std::size_t>(line) < row_.eyes.size() && event->position().x() > width() - Look::Get().Px(28))
				return look(line);
			// one that can be dragged is only picked once it wasn't
			if (row_.move)
				held_ = to_ = line;
			else if (auto pick = row_.pick)
				pick(line);
		}

		void mouseReleaseEvent(QMouseEvent*) override
		{
			const int held = std::exchange(held_, -1), from = std::exchange(dragged_, -1);
			update();
			if (auto move = row_.move; move && from >= 0 && to_ != from)
				move(from, to_);
			else if (auto pick = row_.pick; pick && held >= 0 && from < 0)
				pick(held);
		}

		void mouseMoveEvent(QMouseEvent* event) override
		{
			const int line = static_cast<int>(event->position().y()) / LineHeight();
			if (held_ >= 0)
			{
				const int to = std::clamp(line, 0, static_cast<int>(row_.lines.size()) - 1);
				if (dragged_ < 0 && to == held_)
					return;
				dragged_ = held_;
				to_ = to;
				return update();
			}
			if (line == tipped_ || line < 0 || line >= static_cast<int>(row_.lines.size()))
				return;
			tipped_ = line;
			HideTip();
			const auto& look = Look::Get();
			const auto& texts = row_.lines[static_cast<std::size_t>(line)];
			const auto columns = Columns(Room());
			bool cut = false;
			QStringList all;
			for (std::size_t i = 0; i < texts.size(); ++i)
			{
				cut = cut || look.TextWidth(Q(texts[i])) > (row_.pictures ? width() - look.Px(46) : columns[i].second);
				all.push_back(Q(texts[i]));
			}
			if (cut)
				ShowTip({mapToGlobal(QPoint(0, line * LineHeight())), QSize(width(), LineHeight())}, all.join("  "), {});
		}

		void leaveEvent(QEvent*) override
		{
			tipped_ = -1;
			HideTip();
		}

	private:
		/// For the columns
		int Room() const { return width() - 2 - Look::Get().Px(16 + (row_.icons.empty() ? 0 : 21) + (row_.eyes.empty() ? 0 : 26)); }

		int tipped_ = -1;
		/// The line the mouse is held on, the one it drags, and where to
		int held_ = -1;
		int dragged_ = -1;
		int to_ = -1;
		PropertyRow row_;
	};

	PropertyView::PropertyView(QWidget* parent, bool boxed, int labelWidth) : QWidget(parent), boxed_(boxed), labelWidth_(labelWidth)
	{
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
	}

	bool PropertyView::IsOpen(const PropertyPanel& panel) const
	{
		auto open = open_.find(panel.name);
		return open != open_.end() ? open->second : panel.open;
	}

	void PropertyView::SetOpen(const std::string& panel, bool open)
	{
		open_[panel] = open;
		auto given = given_;
		if (!given.empty())
		{
			auto top = std::move(given.front().rows);
			given.erase(given.begin());
			Show(std::move(top), std::move(given));
		}
	}

	void PropertyView::Show(std::vector<PropertyRow> top, PropertyPanels panels)
	{
		panels.insert(panels.begin(), PropertyPanel{{}, std::move(top), true, nullptr, nullptr});
		given_ = panels;
		bool same = panels.size() == shown_.size();
		for (std::size_t i = 0; i < panels.size(); ++i)
		{
			auto& panel = panels[i];
			panel.open = IsOpen(panel);
			if (!panel.open)
				panel.rows.clear();
			else if (panel.fill)
				panel.rows = panel.fill();
			same = same && panel.open == shown_[i].open;
		}
		same = same && SameFields(panels, shown_);
		const auto before = std::exchange(shown_, std::move(panels));
		if (!same || !body_)
		{
			Make(before);
			return ShowPicked(before);
		}
		for (std::size_t i = 0; i < shown_.size(); ++i)
		{
			if (headings_[i])
			{
				headings_[i]->add = Adder(shown_[i]);
				headings_[i]->remove = shown_[i].remove;
			}
			for (std::size_t row = 0; row < shown_[i].rows.size(); ++row)
			{
				const auto& from = shown_[i].rows[row];
				auto& to = rows_[i][row];
				for (std::size_t field = 0; field < from.fields.size(); ++field)
					to.fields[field]->Set(from.fields[field]);
				if (to.lines)
					to.lines->Set(from);
			}
		}
	}

	void PropertyView::Fit()
	{
		const auto& look = Look::Get();
		const int gap = look.Px(8), room = std::max(0, width() - (boxed_ ? look.Px(8) * 2 : 0));
		int wide = look.Px(labelWidth_);
		for (std::size_t i = 0; wholeLabels && i < lines_.size(); ++i)
			wide = std::max(wide, lines_[i].label->sizeHint().width());
		const int label = std::min(wide, (room - gap) / 2);
		const bool above = label < look.Px(labelWidth_) && room - gap - label < look.Px(60);
		for (const auto& line : lines_)
		{
			line.layout->setDirection(above ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
			line.layout->setSpacing(above ? 0 : gap);
			line.label->SetAlign(above ? Qt::AlignLeft : Qt::AlignRight);
			line.label->setFixedWidth(above ? room : std::max(0, label));
		}
	}

	void PropertyView::resizeEvent(QResizeEvent*)
	{
		Fit();
	}

	std::function<void()> PropertyView::Adder(const PropertyPanel& panel)
	{
		if (!panel.add || panel.open)
			return panel.add;
		return [this, name = panel.name, add = panel.add] {
			SetOpen(name, true);
			add();
		};
	}

	void PropertyView::TypeNext(Field& from, bool back)
	{
		std::vector<Field*> fields;
		for (const auto& panel : rows_)
		{
			for (const auto& row : panel)
				fields.insert(fields.end(), row.fields.begin(), row.fields.end());
		}
		if (back)
			std::ranges::reverse(fields);
		std::ranges::rotate(fields, std::ranges::find(fields, &from));
		const auto to = std::find_if(fields.begin() + 1, fields.end(), [](const Field* field) { return field->CanType(); });
		if (auto* line = from.Typing())
			line->End(true);
		if (to != fields.end())
			(*to)->Type();
	}

	void PropertyView::ShowPicked(const PropertyPanels& before)
	{
		if (!picked)
			return;
		// the first panel is what's above the named ones
		for (std::size_t i = 1; i < shown_.size(); ++i)
		{
			const auto was = std::ranges::find(before, shown_[i].name, &PropertyPanel::name);
			for (std::size_t row = 0; was != before.end() && row < shown_[i].rows.size(); ++row)
			{
				const auto& now = shown_[i].rows[row];
				const auto same = [&](const PropertyRow& each) { return each.picked == now.picked && each.lines.size() == now.lines.size(); };
				if (now.picked < 0 || !rows_[i][row].lines || std::ranges::any_of(was->rows, same))
					continue;
				// in the layout it's about to have
				const auto* section = headings_[i]->parentWidget();
				resize(std::max(1, width()), std::max(height(), layout()->totalSizeHint().height()));
				layout()->activate();
				const int top = rows_[i][row].lines->mapTo(this, QPoint(0, rows_[i][row].lines->LineHeight() * now.picked)).y();
				picked({0, top, 1, section->mapTo(this, QPoint(0, section->height())).y() - top});
			}
		}
	}

	void PropertyView::AddField(Row& row, QWidget* parent, const Property& property)
	{
		auto* field = MakeField(parent, property);
		field->next = [this, field](bool back) { TypeNext(*field, back); };
		row.fields.push_back(field);
	}

	void PropertyView::MakeRow(QVBoxLayout& layout, QWidget* parent, const PropertyRow& row, bool first, Row& made)
	{
		const auto& look = Look::Get();
		if (row.form == PropertyRow::Form::List)
		{
			made.lines = new Lines(parent, row);
			layout.addWidget(made.lines);
			layout.addSpacing(look.Px(4));
			return;
		}
		if (row.form == PropertyRow::Form::Stack)
		{
			if (!first)
				layout.addSpacing(look.Px(10));
			if (!row.label.empty())
			{
				auto* label = new Label(parent, Q(row.label));
				label->setFixedHeight(look.Px(13));
				layout.addWidget(label);
				layout.addSpacing(look.Px(6));
			}
			auto* stack = new QVBoxLayout;
			stack->setSpacing(0);
			for (const auto& property : row.fields)
			{
				AddField(made, parent, property);
				made.fields.back()->Join(false, stack->count() > 0);
				stack->addWidget(made.fields.back());
			}
			layout.addLayout(stack);
			return;
		}
		auto* line = new QBoxLayout(QBoxLayout::LeftToRight);
		line->setSpacing(look.Px(8));
		if (row.form == PropertyRow::Form::Labelled)
		{
			auto* label = new Label(parent, Q(row.label), Qt::AlignRight);
			lines_.push_back({line, label});
			line->addWidget(label);
		}
		auto* fields = new QHBoxLayout;
		fields->setSpacing(0);
		for (const auto& property : row.fields)
		{
			AddField(made, parent, property);
			// a letter is as wide as the others beside it
			const bool check = property.kind == Property::Kind::Check, letter = check && property.icon.size() == 1, icon = check && property.icon.size() > 1;
			if (icon && fields->count() > 0)
				fields->addSpacing(look.Px(4));
			made.fields.back()->Join(fields->count() > 0 && !icon, false);
			fields->addWidget(made.fields.back(), check && !letter ? 0 : 1);
		}
		if (!row.fields.empty() && row.fields.back().kind == Property::Kind::Check && row.fields.back().icon.empty())
			fields->addStretch(1);
		line->addLayout(fields, 1);
		layout.addLayout(line);
		layout.addSpacing(look.Px(4));
	}

	void PropertyView::Make(const PropertyPanels& before)
	{
		const auto& look = Look::Get();
		// typing goes on in the field that takes its place
		struct Typed
		{
			std::string panel;
			std::size_t row = 0;
			std::size_t field = 0;
			Line* line = nullptr;
		};
		std::optional<Typed> typed;
		for (std::size_t i = 0; i < rows_.size(); ++i)
		{
			for (std::size_t row = 0; row < rows_[i].size(); ++row)
			{
				for (std::size_t field = 0; field < rows_[i][row].fields.size(); ++field)
				{
					if (auto* line = rows_[i][row].fields[field]->Typing())
						typed = Typed{before[i].name, row, field, line};
				}
			}
		}
		lines_.clear();
		if (typed)
			typed->line->done = nullptr;
		auto* old = body_;
		if (body_)
		{
			// one of its fields may be what changed it
			layout()->removeWidget(body_);
			body_->deleteLater();
		}
		rows_.assign(shown_.size(), {});
		headings_.assign(shown_.size(), nullptr);
		lines_.clear();
		body_ = new QWidget(this);
		auto* all = new QVBoxLayout(body_);
		all->setContentsMargins(0, 0, 0, 0);
		all->setSpacing(0);
		for (std::size_t i = 0; i < shown_.size(); ++i)
		{
			const auto& panel = shown_[i];
			const bool named = !panel.name.empty();
			if (!named && panel.rows.empty())
				continue;
			auto* section = new QWidget(body_);
			auto* inside = new QVBoxLayout(section);
			inside->setSpacing(0);
			const int edge = named && boxed_ ? look.Px(8) : 0;
			inside->setContentsMargins(edge, 0, edge, named && boxed_ && !panel.rows.empty() ? look.Px(panel.rows.back().form == PropertyRow::Form::Stack ? 8 : 2) : 0);
			if (named)
			{
				if (boxed_)
				{
					auto palette = section->palette();
					palette.setColor(QPalette::Window, look(Color::Section));
					section->setPalette(palette);
					section->setAutoFillBackground(true);
				}
				auto* heading = new Heading(section, Q(panel.name), panel.open, look.Px(boxed_ ? 32 : 28));
				heading->toggle = [this, name = panel.name, open = panel.open] { SetOpen(name, !open); };
				heading->add = Adder(panel);
				heading->remove = panel.remove;
				headings_[i] = heading;
				inside->addWidget(heading);
			}
			for (std::size_t row = 0; row < panel.rows.size(); ++row)
				MakeRow(*inside, section, panel.rows[row], row == 0, rows_[i].emplace_back());
			all->addWidget(section);
			if (i + 1 < shown_.size())
				all->addSpacing(look.Px(named ? 6 : 4));
		}
		all->addStretch(1);
		Fit();
		layout()->addWidget(body_);
		if (isVisible())
			body_->show();
		for (std::size_t i = 0; typed && i < shown_.size(); ++i)
		{
			if (shown_[i].name != typed->panel || typed->row >= rows_[i].size() || typed->field >= rows_[i][typed->row].fields.size())
				continue;
			auto* field = rows_[i][typed->row].fields[typed->field];
			if (!field->CanType())
				continue;
			field->Type();
			auto* line = field->Typing();
			if (!line)
				continue;
			line->setText(typed->line->text());
			line->setModified(typed->line->isModified());
			if (typed->line->hasSelectedText())
				line->setSelection(typed->line->selectionStart(), typed->line->selectionLength());
			else
				line->setCursorPosition(typed->line->cursorPosition());
		}
		if (old)
			old->hide();
		if (resized)
			resized();
	}
}
