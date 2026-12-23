#include "editor_qt/object_panel.h"

#include "editor_qt/drag.h"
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
		PlaceName();
		viewport()->update();
	}

	void ObjectList::resizeEvent(QResizeEvent*)
	{
		Update();
		Follow();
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

	void ObjectList::Follow()
	{
		const auto& selection = app_.editor.selection;
		const auto was = std::exchange(selected_, selection.Size());
		// not for a whole lot of them at once
		if (std::exchange(active_, selection.Active()) != selection.Active() && selection.Active() && (selected_ == 1 || selected_ == was + 1))
			ScrollTo(selection.Active());
	}

	void ObjectList::scrollContentsBy(int, int)
	{
		PlaceName();
		viewport()->update();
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
		drawn_.clear();
		bool folderDrawn = false;
		app_.editor.Tree().Visit(first, count, [&](std::size_t row, const ObjectTree::Row& at) {
			drawn_.push_back(at.object->id);
			folderDrawn = folderDrawn || over_ == at.object->id;
			const int y = static_cast<int>(row - first) * height;
			const bool on = at.object->id == editor.selection.Active();
			const QRect line(0, y, wide, height);
			if (on)
				painter.fillRect(line, look(Color::Selected));
			else if (editor.selection.Has(at.object->id))
			{
				auto fill = look(Color::Selected);
				fill.setAlphaF(0.4f);
				painter.fillRect(line, fill);
			}
			else if (row % 2 == 1)
				painter.fillRect(line, look(Color::Rows));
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
			const auto after = at.folder ? (at.open || at.inside == 0 ? QString() : Q(NumberText(static_cast<double>(at.inside)))) : at.object->entity || name.isEmpty() ? Q(TypeOf(*at.object)) : QString();
			if (!after.isEmpty() && after != name && end > x)
				look.Text(painter, {x, y, end - x, height}, after, dim);
		});
		if (!dragging_ || !over_)
			return;
		// the folder, or the row when it's scrolled away
		const auto marked = std::ranges::find(drawn_, folderDrawn ? *over_ : overRow_);
		const bool whole = !*over_ || marked == drawn_.end();
		painter.setPen(look(Color::Selected));
		painter.drawRect((whole ? viewport()->rect() : QRect(0, static_cast<int>(marked - drawn_.begin()) * height, wide, height)).adjusted(0, 0, -1, -1));
	}

	std::optional<std::size_t> ObjectList::RowAt(int y) const
	{
		const auto place = static_cast<std::size_t>(std::max(0, y) / RowHeight());
		return y >= 0 && place < drawn_.size() ? app_.editor.Tree().RowOf(drawn_[place]) : std::nullopt;
	}

	void ObjectList::Select(Id id, Qt::KeyboardModifiers keys)
	{
		auto& editor = app_.editor;
		const auto from = editor.Tree().RowOf(last_), to = editor.Tree().RowOf(id);
		if (keys & Qt::ShiftModifier && from && to)
			editor.SelectRows(*from, *to);
		else
		{
			editor.Select(id, keys & Qt::ControlModifier);
			last_ = id;
		}
		active_ = editor.selection.Active();
	}

	void ObjectList::DragEyes(std::size_t row)
	{
		auto& editor = app_.editor;
		const auto first = std::min(row, lastEye_), count = std::max(row, lastEye_) - first + 1;
		const bool again = !eyes_.empty();
		editor.Tree().Visit(first, count, [&](std::size_t, const ObjectTree::Row& at) { eyes_.insert(at.object->id); });
		lastEye_ = row;
		editor.Change(hide_ ? "Hide Selected" : "Show Hidden Objects", again, [&](Document::Draft& draft) {
			for (auto id : eyes_)
			{
				const auto& found = draft.Find(id);
				if (!found || found->hidden == hide_)
					continue;
				auto object = *found;
				object.hidden = hide_;
				draft.Put(std::move(object));
			}
		});
	}

	void ObjectList::mousePressEvent(QMouseEvent* event)
	{
		HideTip();
		setFocus();
		if (event->button() != Qt::LeftButton)
			return;
		Release();
		MouseDrag::Begin(*this, Qt::LeftButton, [this] {
			if (!eyes_.empty())
				app_.editor.Change({}, true, [](Document::Draft&) {});
			Release();
		});
		auto& tree = app_.editor.Tree();
		pressedAt_ = event->position().toPoint();
		const auto row = RowAt(pressedAt_.y());
		if (!row)
		{
			app_.editor.Select({}, false);
			return;
		}
		const auto at = tree.At(*row);
		const auto id = at.object->id;
		const auto& look = Look::Get();
		if (pressedAt_.x() >= viewport()->width() - look.Px(28))
		{
			hide_ = !at.object->hidden;
			lastEye_ = *row;
			DragEyes(*row);
			return;
		}
		if (at.folder && pressedAt_.x() >= look.Px(8 + at.depth * 18 - 2) && pressedAt_.x() < look.Px(8 + at.depth * 18 + 20))
		{
			tree.SetOpen(id, !at.open, event->modifiers() & Qt::ShiftModifier);
			Update();
			return;
		}
		// what's selected may be about to be dragged
		if (!app_.editor.selection.Has(id) || event->modifiers() != Qt::NoModifier)
			Select(id, event->modifiers());
		if (app_.editor.selection.Has(id))
			pressed_ = id;
	}

	void ObjectList::mouseMoveEvent(QMouseEvent* event)
	{
		const auto at = event->position().toPoint();
		if (event->buttons() == Qt::NoButton)
			return ShowName(at);
		if (!pressed_ && eyes_.empty())
			return;
		if (pressed_ && !dragging_ && (at - pressedAt_).manhattanLength() < 6)
			return;
		if (at.y() < 0 || at.y() >= viewport()->height())
			verticalScrollBar()->setValue(verticalScrollBar()->value() + (at.y() < 0 ? -1 : 1));
		if (pressed_)
			return DragTo(at);
		if (const auto row = RowAt(at.y()); row && *row != lastEye_)
			DragEyes(*row);
	}

	void ObjectList::DragTo(const QPoint& at)
	{
		dragging_ = true;
		std::optional<Id> over;
		Id overRow;
		if (viewport()->rect().contains(at))
		{
			over = Id{};
			if (const auto row = RowAt(at.y()))
			{
				const auto found = app_.editor.Tree().At(*row);
				over = found.folder ? found.object->id : found.object->folder;
				overRow = found.object->id;
			}
		}
		if (over_ != over || overRow_ != overRow)
		{
			over_ = over;
			overRow_ = overRow;
			viewport()->update();
		}
	}

	void ObjectList::Release()
	{
		pressed_ = {};
		dragging_ = false;
		over_.reset();
		eyes_.clear();
		viewport()->update();
	}

	void ObjectList::MoveInto(Id into)
	{
		auto& editor = app_.editor;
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
		const auto pressed = pressed_;
		const auto over = over_;
		const bool dragged = dragging_;
		Release();
		if (dragged && over)
			MoveInto(*over);
		else if (!dragged && pressed && event->modifiers() == Qt::NoModifier && app_.editor.selection.Size() > 1)
			Select(pressed, {});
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

	bool ObjectList::viewportEvent(QEvent* event)
	{
		if (event->type() == QEvent::Leave || event->type() == QEvent::Wheel)
		{
			tipped_ = {};
			HideTip();
		}
		return QAbstractScrollArea::viewportEvent(event);
	}

	void ObjectList::ShowName(const QPoint& at)
	{
		const auto row = RowAt(at.y());
		const auto found = row ? app_.editor.Tree().At(*row) : ObjectTree::Row{};
		const auto id = found.object ? found.object->id : Id{};
		const int wide = Look::Get().Px(28);
		const bool eye = at.x() >= viewport()->width() - wide;
		if (tipped_ == id && onEye_ == eye)
			return;
		tipped_ = id;
		onEye_ = eye;
		HideTip();
		if (!id)
			return;
		if (eye)
			return ShowTipOn(*viewport(), {viewport()->width() - wide, at.y() / RowHeight() * RowHeight(), wide, RowHeight()}, "Hide in Viewport", TipPlace::Beside);
		// over the one that's cut
		const auto& look = Look::Get();
		const int x = look.Px(8 + found.depth * 18 + 44);
		const auto name = Q(found.object->name.Str());
		const int top = (static_cast<int>(*row) - verticalScrollBar()->value()) * RowHeight();
		if (x + look.TextWidth(name) > viewport()->width() - look.Px(30))
			ShowTip({viewport()->mapToGlobal(QPoint(x - look.Px(10), top - look.Px(9))), QSize(1, 1)}, name, {});
	}

	void ObjectList::PlaceName()
	{
		const auto row = name_ ? app_.editor.Tree().RowOf(renamed_) : std::nullopt;
		if (!row)
			return;
		const auto& look = Look::Get();
		const int x = look.Px(8 + app_.editor.Tree().At(*row).depth * 18 + 40);
		// one far away would be too many pixels
		const auto from = std::clamp(static_cast<long long>(*row) - verticalScrollBar()->value(), -10ll, 10000ll);
		name_->setGeometry(x, static_cast<int>(from) * RowHeight(), std::max(look.Px(60), viewport()->width() - look.Px(30) - x), RowHeight());
	}

	void ObjectList::Rename(Id id)
	{
		if (name_)
			name_->End(true);
		ScrollTo(id);
		const auto row = app_.editor.Tree().RowOf(id);
		if (!row)
			return;
		HideTip();
		renamed_ = id;
		name_ = new Line(viewport());
		name_->setText(Q(app_.editor.Tree().At(*row).object->name.Str()));
		name_->setTextMargins(-Look::Get().Px(3), 0, 0, 0);
		name_->done = [this](bool apply) {
			auto* line = std::exchange(name_, nullptr);
			const auto to = line->text().toStdString();
			line->hide();
			line->deleteLater();
			if (apply && !to.empty())
				app_.editor.ChangeObject("Rename", false, renamed_, [&](Object& changed) { changed.name = to; });
		};
		PlaceName();
		name_->selectAll();
		name_->show();
		if (!app_.background)
			window()->activateWindow();
		name_->setFocus();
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
			last_ = active_ = id;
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
		app.editor.Tell(Editor::What::Rows);
	}

	void ObjectPanel::Tell(Editor::What what)
	{
		// another map has a tree of its own
		if (what == Editor::What::Map)
			Filter();
		if (what == Editor::What::Map || what == Editor::What::Objects || what == Editor::What::Rows || what == Editor::What::Selection)
			list_->Update();
		if (what == Editor::What::Map || what == Editor::What::Selection)
			list_->Follow();
	}

	void ObjectPanel::Rename(Id id)
	{
		list_->Rename(id);
	}

	void ObjectPanel::ShowActive()
	{
		list_->ScrollTo(app.editor.selection.Active());
	}

	std::vector<std::string_view> ObjectPanel::Places() const
	{
		return {"Outliner", "Object Mode", "Window"};
	}
}
