#include "editor_qt/object_panel.h"

#include "editor_qt/logic/menus.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/pages.h"
#include "editor_qt/look.h"
#include "editor_qt/widgets.h"

#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>
#include <limits>

namespace gmx::editor
{
	ObjectList::ObjectList(QWidget* parent, Application& app) : QAbstractScrollArea(parent), app_(app)
	{
		setFrameShape(QFrame::NoFrame);
		setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		setFocusPolicy(Qt::ClickFocus);
		setMinimumSize(0, 0);
		viewport()->setMouseTracking(true);
	}

	int ObjectList::RowHeight() const
	{
		return Look::Get().Px(24);
	}

	void ObjectList::Update()
	{
		// in rows, a million of them is more pixels than a scroll bar has at a large size
		const auto rows = static_cast<long long>(app_.editor.Tree().RowCount());
		const int page = std::max(1, viewport()->height() / RowHeight());
		verticalScrollBar()->setRange(0, static_cast<int>(std::clamp(rows - page, 0ll, static_cast<long long>(std::numeric_limits<int>::max()))));
		verticalScrollBar()->setPageStep(page);
		verticalScrollBar()->setSingleStep(1);
		viewport()->update();
	}

	void ObjectList::resizeEvent(QResizeEvent*)
	{
		Update();
	}

	void ObjectList::ScrollTo(Id id)
	{
		app_.editor.Tree().Reveal(id);
		Update();
		if (auto row = app_.editor.Tree().RowOf(id))
		{
			const int at = static_cast<int>(*row), top = verticalScrollBar()->value(), page = verticalScrollBar()->pageStep();
			if (at < top || at >= top + page)
				verticalScrollBar()->setValue(at - page / 2);
		}
	}

	void ObjectList::paintEvent(QPaintEvent*)
	{
		const auto& look = Look::Get();
		const auto& editor = app_.editor;
		QPainter painter(viewport());
		painter.fillRect(viewport()->rect(), look(Color::Panel));
		const int height = RowHeight(), icon = look.Px(16), top = (height - icon) / 2, wide = viewport()->width();
		const auto first = static_cast<std::size_t>(verticalScrollBar()->value());
		const auto count = static_cast<std::size_t>(viewport()->height() / height + 2);
		app_.editor.Tree().Visit(first, count, [&](std::size_t row, const ObjectTree::Row& at) {
			const int y = static_cast<int>(row - first) * height;
			const bool on = editor.selection.Has(at.object->id);
			const QRect line(0, y, wide, height);
			if (on)
				painter.fillRect(line, look(Color::Selected));
			else if (row % 2 == 1)
				painter.fillRect(line, look(Color::Rows));
			if (dragging_ && over_ == row)
			{
				painter.setPen(look(Color::Selected));
				painter.drawRect(line.adjusted(0, 0, -1, -1));
			}
			auto text = look(on ? Color::SelectedText : Color::Text), dim = look(on ? Color::SelectedDim : Color::Dim);
			auto eye = look(on ? Color::SelectedText : Color::Dim);
			const bool hidden = at.hidden || at.object->hidden;
			if (hidden)
			{
				text.setAlphaF(0.5f);
				dim.setAlphaF(0.5f);
			}
			look.Icon(painter, at.object->hidden ? "hidden" : "eye", QRect(wide - look.Px(24), y + top, icon, icon), eye);

			int x = look.Px(8 + at.depth * 18);
			if (at.folder)
				look.Icon(painter, at.open ? "down" : "right", QRect(x, y + top, icon, icon), text);
			x += look.Px(22);
			look.Icon(painter, Q(IconOf(*at.object)), QRect(x, y + top, icon, icon), at.folder && !on ? look(Color::Folder) : text);
			x += look.Px(22);
			const int end = wide - look.Px(30);
			const auto name = Q(at.object->name.Str());
			look.Text(painter, {x, y, std::max(0, end - x), height}, name, text);
			x += look.TextWidth(name) + look.Px(6);
			const auto after = at.folder ? (at.open || at.inside == 0 ? QString() : Q(NumberText(static_cast<double>(at.inside)))) : at.object->entity ? Q(at.object->entity->classname.Str()) : QString();
			if (!after.isEmpty() && after != name && end > x)
				look.Text(painter, {x, y, end - x, height}, after, dim);
		});
	}

	std::optional<std::size_t> ObjectList::RowAt(int y) const
	{
		if (y < 0)
			return std::nullopt;
		const auto row = static_cast<std::size_t>(verticalScrollBar()->value() + y / RowHeight());
		return row < app_.editor.Tree().RowCount() ? std::optional(row) : std::nullopt;
	}

	void ObjectList::Click(std::size_t row, int x, Qt::KeyboardModifiers keys)
	{
		auto& editor = app_.editor;
		const auto at = editor.Tree().At(row);
		const auto& look = Look::Get();
		const auto id = at.object->id;
		if (x >= viewport()->width() - look.Px(28))
		{
			editor.ChangeObject(at.object->hidden ? "Show Hidden Objects" : "Hide Selected", false, id, [](Object& object) { object.hidden = !object.hidden; });
			return;
		}
		if (at.folder && x >= look.Px(8 + at.depth * 18 - 2) && x < look.Px(8 + at.depth * 18 + 20))
		{
			editor.Tree().SetOpen(id, !at.open, keys & Qt::ShiftModifier);
			Update();
			return;
		}
		if (keys & Qt::ShiftModifier && last_ && *last_ < editor.Tree().RowCount())
			editor.SelectRows(*last_, row);
		else
		{
			editor.Select(id, keys & Qt::ControlModifier);
			last_ = row;
		}
	}

	void ObjectList::mousePressEvent(QMouseEvent* event)
	{
		setFocus();
		if (event->button() != Qt::LeftButton)
			return;
		const auto row = RowAt(static_cast<int>(event->position().y()));
		if (!row)
		{
			app_.editor.Select({}, false);
			return;
		}
		pressed_ = row;
		pressedAt_ = event->position().toPoint();
		// what's selected may be about to be dragged
		const auto at = app_.editor.Tree().At(*row);
		if (!app_.editor.selection.Has(at.object->id) || event->modifiers() != Qt::NoModifier || pressedAt_.x() >= viewport()->width() - Look::Get().Px(28) || at.folder)
		{
			Click(*row, pressedAt_.x(), event->modifiers());
			pressed_ = app_.editor.selection.Has(at.object->id) ? row : std::nullopt;
			pressedAt_ = event->position().toPoint();
		}
	}

	void ObjectList::mouseMoveEvent(QMouseEvent* event)
	{
		if (event->buttons() == Qt::NoButton)
		{
			const int wide = Look::Get().Px(28), x = viewport()->width() - wide;
			if (const auto row = RowAt(static_cast<int>(event->position().y())); row && event->position().x() >= x)
				ShowTipOn(*viewport(), {x, static_cast<int>(event->position().y()) / RowHeight() * RowHeight(), wide, RowHeight()}, "Hide in Viewport", TipPlace::Beside);
			else
				HideTip();
		}
		if (!pressed_ || !(event->buttons() & Qt::LeftButton))
			return;
		const auto at = event->position().toPoint();
		if (!dragging_ && (at - pressedAt_).manhattanLength() < 6)
			return;
		dragging_ = true;
		const auto row = RowAt(at.y());
		if (over_ != row)
		{
			over_ = row;
			viewport()->update();
		}
		if (at.y() < 0 || at.y() > viewport()->height())
			verticalScrollBar()->setValue(verticalScrollBar()->value() + (at.y() < 0 ? -1 : 1));
	}

	void ObjectList::MoveInto(const ObjectTree::Row& row)
	{
		auto& editor = app_.editor;
		const auto into = row.object ? row.folder ? row.object->id : row.object->folder : Id{};
		editor.Change("Move to Collection", false, [&](Document::Draft& draft) {
			for (auto id : editor.selection.Ids())
			{
				// not into itself
				bool inside = false;
				for (auto at = into; at && !inside;)
				{
					inside = at == id;
					const auto& folder = draft.Find(at);
					at = folder ? folder->folder : Id{};
				}
				const auto& found = draft.Find(id);
				if (inside || !found || found->folder == into || editor.selection.Has(found->folder))
					continue;
				auto object = *found;
				object.folder = into;
				draft.Put(std::move(object));
			}
		});
	}

	void ObjectList::mouseReleaseEvent(QMouseEvent* event)
	{
		if (event->button() != Qt::LeftButton)
			return;
		const auto pressed = std::exchange(pressed_, std::nullopt);
		if (std::exchange(dragging_, false))
		{
			const auto over = std::exchange(over_, std::nullopt);
			MoveInto(over ? app_.editor.Tree().At(*over) : ObjectTree::Row{});
			viewport()->update();
		}
		else if (pressed && event->modifiers() == Qt::NoModifier && app_.editor.selection.Size() > 1)
			Click(*pressed, viewport()->width() / 2, {});
	}

	void ObjectList::mouseDoubleClickEvent(QMouseEvent* event)
	{
		const auto row = RowAt(static_cast<int>(event->position().y()));
		if (event->button() != Qt::LeftButton || !row)
			return;
		const auto at = app_.editor.Tree().At(*row);
		const auto& look = Look::Get();
		const int x = static_cast<int>(event->position().x());
		if (x >= look.Px(8 + at.depth * 18 + 20) && x < viewport()->width() - look.Px(28))
			Rename(at.object->id);
		else
			mousePressEvent(event);
	}

	void ObjectList::Rename(Id id)
	{
		FinishRename(true);
		ScrollTo(id);
		const auto row = app_.editor.Tree().RowOf(id);
		if (!row)
			return;
		const auto& look = Look::Get();
		const auto at = app_.editor.Tree().At(*row);
		const int x = look.Px(8 + at.depth * 18 + 40);
		renamed_ = id;
		name_ = new QLineEdit(Q(at.object->name.Str()), viewport());
		name_->setTextMargins(-look.Px(3), 0, 0, 0);
		name_->setGeometry(x, (static_cast<int>(*row) - verticalScrollBar()->value()) * RowHeight(), std::max(look.Px(60), viewport()->width() - look.Px(30) - x), RowHeight());
		QObject::connect(name_, &QLineEdit::editingFinished, this, [this] { FinishRename(true); });
		name_->selectAll();
		name_->show();
		name_->setFocus();
	}

	void ObjectList::FinishRename(bool apply)
	{
		if (!name_)
			return;
		auto* line = std::exchange(name_, nullptr);
		const auto to = line->text().toStdString();
		line->hide();
		line->deleteLater();
		if (apply && !to.empty())
		{
			const auto& object = app_.editor.Map().Objects().Find(renamed_);
			if (object && object->name != to)
				app_.editor.ChangeObject("Rename", false, renamed_, [&](Object& changed) { changed.name = to; });
		}
	}

	void ObjectList::contextMenuEvent(QContextMenuEvent* event)
	{
		if (const auto row = RowAt(event->pos().y()))
		{
			if (const auto at = app_.editor.Tree().At(*row); !app_.editor.selection.Has(at.object->id))
				app_.editor.Select(at.object->id, false);
		}
		QMenu menu(this);
		FillMenu(menu, app_, ObjectMenu(Mode::Object));
		menu.exec(event->globalPos());
	}

	void ObjectList::keyPressEvent(QKeyEvent* event)
	{
		auto& editor = app_.editor;
		const auto rows = editor.Tree().RowCount();
		const auto active = editor.Tree().RowOf(editor.selection.Active());
		const int key = event->key();
		if (key == Qt::Key_F2 && editor.Active())
			return Rename(editor.selection.Active());
		if (key == Qt::Key_PageUp || key == Qt::Key_PageDown)
		{
			verticalScrollBar()->triggerAction(key == Qt::Key_PageUp ? QScrollBar::SliderPageStepSub : QScrollBar::SliderPageStepAdd);
			return;
		}
		if (rows == 0)
			return event->ignore();
		if (key == Qt::Key_Up || key == Qt::Key_Down)
		{
			const auto to = !active ? 0 : key == Qt::Key_Up ? (*active > 0 ? *active - 1 : 0) : std::min(rows - 1, *active + 1);
			const auto id = editor.Tree().At(to).object->id;
			if (event->modifiers() & Qt::ShiftModifier)
			{
				if (!editor.selection.Has(id))
					editor.Select(id, true);
			}
			else
				editor.Select(id, false);
			last_ = to;
			ScrollTo(id);
		}
		else if ((key == Qt::Key_Left || key == Qt::Key_Right) && active)
		{
			editor.Tree().SetOpen(editor.selection.Active(), key == Qt::Key_Right, event->modifiers() & Qt::ShiftModifier);
			Update();
		}
		else
			event->ignore();
	}

	ObjectPanel::ObjectPanel(Application& app, AreaHost& host, int area, const std::string& state) : Panel(app, host, area)
	{
		// "1101 door": the kinds shown, then the search
		if (state.size() > kinds_.size())
		{
			for (std::size_t i = 0; i < kinds_.size(); ++i)
				kinds_[i] = state[i] == '1';
		}
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		auto* header = new HeaderStrip(this);
		header->Add(KindButton(header));
		search_ = new SearchField(header);
		header->Add(search_, 1);
		filter_ = new Button(header, "filter", {}, true);
		SetTip(*filter_, "Filter");
		filter_->menu = [this](QMenu& menu) {
			constexpr const char* names[] = {"Meshes", "Curves", "Entities", "Others"};
			for (std::size_t i = 0; i < kinds_.size(); ++i)
			{
				QObject::connect(AddCheck(menu, names[i], kinds_[i]), &QAction::triggered, this, [this, i](bool on) {
					kinds_[i] = on;
					Filter();
				});
			}
			StayOpen(menu);
		};
		header->Add(filter_);
		layout->addWidget(header);
		list_ = new ObjectList(this, app);
		layout->addWidget(list_, 1);
		if (state.size() > kinds_.size() + 1)
			search_->setText(Q(std::string_view(state).substr(kinds_.size() + 1)));
		QObject::connect(search_, &QLineEdit::textChanged, this, [this] { Filter(); });
		Filter();
	}

	std::string ObjectPanel::State() const
	{
		std::string text;
		for (const bool kind : kinds_)
			text += kind ? '1' : '0';
		return text + " " + search_->text().toStdString();
	}

	void ObjectPanel::Filter()
	{
		app.editor.Tree().Search(search_->text().toStdString());
		const bool all = std::ranges::all_of(kinds_, [](bool each) { return each; });
		app.editor.Tree().SetFilter(all ? ObjectTree::Filter() : [kinds = kinds_](const Object& object) {
			return kinds[object.entity ? 2 : std::holds_alternative<MeshPtr>(object.shape) ? 0 : std::holds_alternative<CurvePtr>(object.shape) ? 1 : 3];
		});
		filter_->SetOn(!all);
		app.editor.Tell(Editor::What::Objects);
	}

	void ObjectPanel::Tell(Editor::What what)
	{
		// another map has a tree of its own
		if (what == Editor::What::Map)
			Filter();
		if (what == Editor::What::Map || what == Editor::What::Objects || what == Editor::What::Selection)
			list_->Update();
	}

	std::vector<std::string_view> ObjectPanel::Places() const
	{
		return {"Outliner", "Object Mode", "Window"};
	}
}
