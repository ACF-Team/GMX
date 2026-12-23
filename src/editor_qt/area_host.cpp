#include "editor_qt/area_host.h"

#include "editor_qt/drag.h"
#include "editor_qt/look.h"
#include "editor_qt/view_panel.h"
#include "editor_qt/widgets.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace gmx::editor
{
	namespace
	{
		QRect Of(const Rect& rect)
		{
			return {rect.x, rect.y, rect.width, rect.height};
		}
	}

	/// Drawn over the areas while a corner is dragged
	class AreaHost::Preview : public QWidget
	{
	public:
		explicit Preview(QWidget* parent) : QWidget(parent)
		{
			setAttribute(Qt::WA_TransparentForMouseEvents);
			hide();
		}

		void Show(const QRect& filled, const QLine& line)
		{
			filled_ = filled;
			line_ = line;
			setGeometry(parentWidget()->rect());
			show();
			raise();
			update();
		}

	protected:
		void paintEvent(QPaintEvent*) override
		{
			QPainter painter(this);
			auto color = Look::Get()(Color::Selected);
			if (!line_.isNull())
			{
				painter.setPen(QPen(color, Look::Get().Px(3)));
				painter.drawLine(line_);
			}
			if (filled_.isEmpty())
				return;
			painter.setPen(QPen(color, 2));
			color.setAlphaF(0.3f);
			painter.setBrush(color);
			painter.drawRect(filled_.adjusted(1, 1, -2, -2));
		}

	private:
		QRect filled_;
		QLine line_;
	};

	AreaHost::AreaHost(QWidget* parent, Application& app, Areas areas, bool pulledOut)
		: QWidget(parent), app_(app), areas_(std::move(areas)), pulledOut_(pulledOut), preview_(new Preview(this))
	{
		setMouseTracking(true);
		app_.Join(*this);
		Arrange();
	}

	AreaHost::~AreaHost()
	{
		app_.Leave(*this);
		// while there's still something for them to belong to
		for (auto& [area, panel] : panels_)
			delete panel;
	}

	void AreaHost::Keep()
	{
		for (const auto& [id, panel] : panels_)
		{
			if (auto* area = areas_.Find(id))
				area->state = panel->State();
		}
	}

	void AreaHost::Drop(Panel& panel)
	{
		if (app_.Current() == &panel)
		{
			app_.SetCurrent(nullptr);
			lost_ = panel.geometry().center();
		}
		// or the next field in line gets the keyboard
		if (auto* focused = QApplication::focusWidget(); focused && panel.isAncestorOf(focused))
			focused->clearFocus();
		if (auto* view = dynamic_cast<ViewPanel*>(&panel); view && app_.editor.view == &view->state)
			app_.editor.view = nullptr;
		panel.hide();
		panel.deleteLater();
	}

	std::string AreaHost::Text()
	{
		Keep();
		return areas_.Text();
	}

	void AreaHost::Set(Areas areas)
	{
		for (auto& [area, panel] : panels_)
			Drop(*panel);
		panels_.clear();
		dragged_.reset();
		held_ = 0;
		areas_ = std::move(areas);
		Arrange();
	}

	void AreaHost::Again()
	{
		if (auto areas = Areas::Parse(Text()))
			Set(std::move(*areas));
	}

	void AreaHost::Tell(Editor::What what)
	{
		if (what == Editor::What::View)
		{
			// a group's views have one sidebar
			for (const auto& group : areas_.Groups("view"))
			{
				ViewPanel* current = nullptr;
				for (int id : group)
				{
					auto* view = static_cast<ViewPanel*>(PanelOf(id));
					current = view && &view->state == app_.editor.view ? view : current;
				}
				for (int id : group)
				{
					if (current)
						static_cast<ViewPanel*>(PanelOf(id))->state.sidebar = current->state.sidebar;
				}
				if (current)
					Use(*current);
			}
		}
		for (const auto& [id, panel] : panels_)
		{
			// one that's out of sight has to look at another map too
			if (!panel->isHidden() || what == Editor::What::Map)
				panel->Tell(what);
		}
		ArrangeSidebars();
	}

	Panel* AreaHost::PanelOf(int area) const
	{
		auto panel = panels_.find(area);
		return panel != panels_.end() ? panel->second : nullptr;
	}

	Panel* AreaHost::PanelAt(const QPoint& local) const
	{
		for (const auto& [id, panel] : panels_)
		{
			if (!panel->isHidden() && panel->geometry().contains(local))
				return panel;
		}
		return nullptr;
	}

	QRect AreaHost::RectOf(int area) const
	{
		for (const auto& placed : areas_.Place(Whole()))
		{
			if (placed.id == area)
				return Of(placed.rect);
		}
		return {};
	}

	void AreaHost::Arrange()
	{
		const auto placed = areas_.Place(Whole());
		// panels whose area is gone or has another kind now
		std::erase_if(panels_, [&](auto& each) {
			if (areas_.Find(each.first))
				return false;
			Drop(*each.second);
			return true;
		});
		const int full = areas_.Full();
		for (const auto& [id, rect] : placed)
		{
			auto& panel = panels_[id];
			if (!panel)
			{
				const auto* area = areas_.Find(id);
				const auto* kind = KindOf(area->kind);
				panel = (kind ? kind : &PanelKinds().front())->make(app_, *this, id, area->state);
			}
			const bool shown = !full || full == id;
			const auto to = full == id ? this->rect() : Of(rect);
			panel->setGeometry(to);
			panel->setVisible(shown);
		}
		// the mouse is over what's there in its place
		if (lost_)
			app_.SetCurrent(PanelAt(*std::exchange(lost_, std::nullopt)));
		ArrangeSidebars();
		update();
	}

	void AreaHost::ArrangeSidebars()
	{
		std::size_t used = 0;
		ViewPanel* first = nullptr;
		bool current = false;
		for (const auto& group : areas_.Groups("view"))
		{
			QRect all;
			std::vector<ViewPanel*> views;
			for (int id : group)
			{
				auto* view = dynamic_cast<ViewPanel*>(PanelOf(id));
				if (!view || view->isHidden())
					continue;
				views.push_back(view);
				all = all.united(view->geometry());
				first = first ? first : view;
				current = current || &view->state == app_.editor.view;
			}
			if (views.empty())
				continue;
			// the one at the top right
			auto* top = views.front();
			for (auto* view : views)
			{
				if (view->geometry().right() == all.right() && view->geometry().top() == all.top())
					top = view;
			}
			QRect covered;
			if (top->state.sidebar)
			{
				if (used == sidebars_.size())
					sidebars_.push_back(new Sidebar(app_, *this));
				auto* sidebar = sidebars_[used++];
				sidebar->views = views;
				sidebar->Show(*top, all);
				covered = sidebar->isHidden() ? QRect() : sidebar->geometry();
			}
			for (auto* view : views)
			{
				const auto place = view->geometry();
				const QRect axes(place.right() + 1 - Look::Get().Px(102), place.top() + ViewPanel::HeaderHeight(), Look::Get().Px(102), Look::Get().Px(210));
				view->Canvas().SetInset(covered.intersects(axes.intersected(place)) ? std::max(0, place.right() + 1 - covered.left()) : 0);
				view->Canvas().SetShort(views.size() > 2);
			}
		}
		for (auto i = used; i < sidebars_.size(); ++i)
			sidebars_[i]->hide();
		for (const auto& [id, panel] : panels_)
		{
			if (auto* view = dynamic_cast<ViewPanel*>(panel); view && !view->isHidden())
				view->SetOperation(current ? &view->state == app_.editor.view : view == first);
		}
	}

	void AreaHost::Use(ViewPanel& view)
	{
		for (auto* sidebar : sidebars_)
		{
			if (std::ranges::find(sidebar->views, &view) != sidebar->views.end())
				sidebar->Use(view);
		}
	}

	void AreaHost::SetKind(int id, const std::string& kind)
	{
		const auto* area = areas_.Find(id);
		if (!area || area->kind == kind)
			return;
		Keep();
		areas_.SetKind(id, kind);
		if (auto panel = panels_.find(id); panel != panels_.end())
		{
			Drop(*panel->second);
			panels_.erase(panel);
		}
		Arrange();
	}

	int AreaHost::Split(int area, bool sideBySide, double at)
	{
		const auto rect = RectOf(area);
		if (areas_.Full() || (sideBySide ? rect.width() < Areas::MinWidth * 2 + Areas::Gap : rect.height() < Areas::MinHeight * 2 + Areas::Gap))
			return 0;
		Keep();
		const int added = areas_.Split(area, sideBySide, at);
		Arrange();
		return added;
	}

	int AreaHost::Add(int beside, Areas::Where where, Areas::Area area)
	{
		Keep();
		if (auto panel = panels_.find(beside); where == Areas::Where::Over && panel != panels_.end())
		{
			Drop(*panel->second);
			panels_.erase(panel);
		}
		const int added = areas_.Add(beside, where, std::move(area));
		Arrange();
		return added;
	}

	void AreaHost::Join(int area, int over)
	{
		Keep();
		if (areas_.Join(area, over, Whole()) || areas_.Move(area, over, Areas::Where::Over))
			Arrange();
	}

	void AreaHost::Close(int area)
	{
		Keep();
		if (areas_.Close(area))
			Arrange();
		else if (pulledOut_)
			window()->close();
	}

	void AreaHost::Swap(int a, int b)
	{
		areas_.Swap(a, b);
		Arrange();
	}

	void AreaHost::Move(int area, int to, Areas::Where where)
	{
		Keep();
		if (areas_.Move(area, to, where))
			Arrange();
	}

	void AreaHost::ToggleQuad(int area)
	{
		const auto* found = areas_.Find(area);
		if (!found || found->kind != "view" || areas_.Full())
			return;
		for (const auto& group : areas_.Groups("view"))
		{
			if (group.size() != 4 || std::ranges::find(group, area) == group.end())
				continue;
			Keep();
			// the one in perspective is what the others were made from
			const auto kept = std::ranges::find_if(group, [&](int id) { return !ViewState::Parse(areas_.Find(id)->state).camera.orthographic; });
			for (int id : group)
			{
				if (id != (kept != group.end() ? *kept : group.front()))
					areas_.Close(id);
			}
			Arrange();
			return;
		}
		const auto rect = RectOf(area);
		if (rect.width() < Areas::MinWidth * 2 + Areas::Gap || rect.height() < Areas::MinHeight * 2 + Areas::Gap)
			return;
		Keep();
		const int top = areas_.Split(area, true, 0.5), front = areas_.Split(area, false, 0.5), right = areas_.Split(top, false, 0.5);
		for (auto [id, side] : {std::pair(top, Viewpoint::Top), std::pair(front, Viewpoint::Front), std::pair(right, Viewpoint::Right)})
		{
			auto view = ViewState::Parse(areas_.Find(id)->state);
			view.camera.LookFrom(side);
			view.shading = Shading::Wireframe;
			areas_.Find(id)->state = view.Text();
		}
		Arrange();
	}

	void AreaHost::Maximize(int area)
	{
		areas_.SetFull(areas_.Full() ? 0 : area);
		Arrange();
	}

	void AreaHost::PullOut(int id, const QPoint& global, bool copy)
	{
		Keep();
		const auto* area = areas_.Find(id);
		if (!area || (!copy && areas_.Count() == 1))
			return;
		const auto rect = RectOf(id);
		const auto pulled = *area;
		if (!copy)
			Close(id);
		app_.OpenWindow(Areas(pulled), QRect(global - QPoint(Look::Get().Px(40), 0), rect.size()));
	}

	AreaHost::Plan AreaHost::PlanFor(int area, const QPoint& from, const QPoint& to, Qt::KeyboardModifiers keys) const
	{
		Plan plan;
		// windows opened later are in front
		for (auto* host : app_.Hosts())
		{
			if (host->isVisible() && host->rect().contains(host->mapFromGlobal(to)))
				plan.host = host;
		}
		if (!plan.host)
		{
			// one that only goes from its own window to another isn't worth a window
			if (areas_.Count() > 1 && !window()->frameGeometry().contains(to))
				plan.what = Plan::What::PullOut;
			return plan;
		}
		const auto at = plan.host->mapFromGlobal(to);
		for (const auto& placed : plan.host->areas_.Place(plan.host->Whole()))
		{
			if (Of(placed.rect).contains(at))
				plan.area = placed.id;
		}
		if (!plan.area)
			return plan;
		const auto rect = plan.host->RectOf(plan.area);
		const double x = double(at.x() - rect.x()) / std::max(1, rect.width()), y = double(at.y() - rect.y()) / std::max(1, rect.height());
		if (plan.host == this && plan.area == area)
		{
			const auto by = to - from;
			if (by.manhattanLength() < Look::Get().Px(10))
				return plan;
			plan.sideBySide = std::abs(by.x()) > std::abs(by.y());
			plan.at = plan.sideBySide ? x : y;
			if (plan.sideBySide ? rect.width() >= Areas::MinWidth * 2 + Areas::Gap : rect.height() >= Areas::MinHeight * 2 + Areas::Gap)
				plan.what = Plan::What::Split;
			return plan;
		}
		if (keys & Qt::ControlModifier)
		{
			plan.what = plan.host == this ? Plan::What::Swap : Plan::What::Nothing;
			return plan;
		}
		plan.what = Plan::What::Move;
		const double nearest = std::min({x, 1.0 - x, y, 1.0 - y});
		if (nearest >= 0.25 && plan.host == this)
			plan.what = Plan::What::Join;
		else if (nearest < 0.25)
			plan.where = nearest == x ? Areas::Where::Left : nearest == 1.0 - x ? Areas::Where::Right : nearest == y ? Areas::Where::Above : Areas::Where::Below;
		return plan;
	}

	void AreaHost::ShowPlan(int area, const Plan& plan)
	{
		HidePreviews();
		if (plan.what == Plan::What::Split)
		{
			const auto rect = RectOf(area);
			const int x = rect.x() + static_cast<int>(plan.at * rect.width()), y = rect.y() + static_cast<int>(plan.at * rect.height());
			preview_->Show({}, plan.sideBySide ? QLine(x, rect.top(), x, rect.bottom()) : QLine(rect.left(), y, rect.right(), y));
		}
		else if (plan.what == Plan::What::Move || plan.what == Plan::What::Join || plan.what == Plan::What::Swap)
		{
			auto rect = plan.host->RectOf(plan.area);
			const int halfWide = rect.width() / 2, halfTall = rect.height() / 2;
			if (plan.where == Areas::Where::Left)
				rect.setWidth(halfWide);
			else if (plan.where == Areas::Where::Right)
				rect.setLeft(rect.right() + 1 - halfWide);
			else if (plan.where == Areas::Where::Above)
				rect.setHeight(halfTall);
			else if (plan.where == Areas::Where::Below)
				rect.setTop(rect.bottom() + 1 - halfTall);
			plan.host->preview_->Show(rect, {});
		}
		else if (plan.what == Plan::What::PullOut)
			preview_->Show(RectOf(area), {});
	}

	void AreaHost::HidePreviews()
	{
		for (auto* host : app_.Hosts())
			host->preview_->hide();
	}

	void AreaHost::Do(int area, const Plan& plan, const QPoint& at)
	{
		switch (plan.what)
		{
		case Plan::What::Split:
			Split(area, plan.sideBySide, plan.at);
			break;
		case Plan::What::Swap:
			Swap(area, plan.area);
			break;
		case Plan::What::Join:
			Join(area, plan.area);
			break;
		case Plan::What::PullOut:
			PullOut(area, at, false);
			break;
		case Plan::What::Move:
			if (plan.host == this)
				Move(area, plan.area, plan.where);
			else
			{
				// the program always has its main window
				if (areas_.Count() == 1 && !pulledOut_)
					return;
				Keep();
				const auto moved = *areas_.Find(area);
				plan.host->Add(plan.area, plan.where, moved);
				Close(area);
			}
			break;
		default:
			break;
		}
	}

	int AreaHost::CornerAt(const QPoint& at) const
	{
		if (areas_.Full())
			return 0;
		const int size = Look::Get().Px(7);
		for (const auto& placed : areas_.Place(Whole()))
		{
			const auto rect = Of(placed.rect);
			const bool side = at.x() < rect.left() + size || at.x() > rect.right() - size, end = at.y() < rect.top() + size || at.y() > rect.bottom() - size;
			if (side && end && rect.contains(at))
				return placed.id;
		}
		return 0;
	}

	bool AreaHost::HandleCorner(const QMouseEvent& event)
	{
		const auto to = event.globalPosition().toPoint();
		if (!held_)
		{
			held_ = event.type() == QEvent::MouseButtonPress && event.button() == Qt::LeftButton ? CornerAt(mapFromGlobal(to)) : 0;
			heldFrom_ = to;
			if (held_ && event.modifiers() & Qt::ShiftModifier)
				PullOut(std::exchange(held_, 0), to, true);
			else if (!held_)
				return false;
			else
			{
				MouseDrag::Begin(*this, Qt::LeftButton, [this] { CancelDrag(); });
			}
			return true;
		}
		if (event.type() == QEvent::MouseMove)
			ShowPlan(held_, PlanFor(held_, heldFrom_, to, event.modifiers()));
		else if (event.type() == QEvent::MouseButtonRelease && event.button() == Qt::LeftButton)
		{
			HidePreviews();
			const int area = std::exchange(held_, 0);
			Do(area, PlanFor(area, heldFrom_, to, event.modifiers()), to);
		}
		return true;
	}

	void AreaHost::CancelDrag()
	{
		if (std::exchange(held_, 0))
			return HidePreviews();
		dragged_.reset();
		unsetCursor();
		areas_.SetShares(before_);
		Arrange();
	}

	std::optional<Areas::Edge> AreaHost::EdgeAt(const QPoint& at) const
	{
		if (areas_.Full())
			return std::nullopt;
		for (const auto& edge : areas_.Edges(Whole()))
		{
			if (Of(edge.rect).contains(at))
				return edge;
		}
		return std::nullopt;
	}

	void AreaHost::paintEvent(QPaintEvent*)
	{
		QPainter(this).fillRect(rect(), Look::Get()(Color::Window));
	}

	void AreaHost::resizeEvent(QResizeEvent*)
	{
		Arrange();
	}

	void AreaHost::mousePressEvent(QMouseEvent* event)
	{
		const auto at = event->position().toPoint();
		if (event->button() != Qt::LeftButton || !(dragged_ = EdgeAt(at)))
			return;
		before_ = areas_.Shares();
		grabbed_ = dragged_->sideways ? at.y() - dragged_->rect.y : at.x() - dragged_->rect.x;
		MouseDrag::Begin(*this, Qt::LeftButton, [this] { CancelDrag(); });
	}

	void AreaHost::mouseMoveEvent(QMouseEvent* event)
	{
		const auto at = event->position().toPoint();
		if (!dragged_)
		{
			const auto edge = EdgeAt(at);
			setCursor(!edge ? Qt::ArrowCursor : edge->sideways ? Qt::SplitVCursor : Qt::SplitHCursor);
			return;
		}
		// from where it was, what it pushed on the way comes back
		areas_.SetShares(before_);
		areas_.Drag(*dragged_, (dragged_->sideways ? at.y() : at.x()) - grabbed_, Whole());
		Arrange();
	}

	void AreaHost::mouseReleaseEvent(QMouseEvent* event)
	{
		if (event->button() == Qt::LeftButton)
			dragged_.reset();
	}

	void AreaHost::leaveEvent(QEvent*)
	{
		if (!dragged_)
			unsetCursor();
	}

	void AreaHost::contextMenuEvent(QContextMenuEvent* event)
	{
		const auto edge = EdgeAt(event->pos());
		if (!edge)
			return;
		const auto reach = Areas::Gap + 1;
		const auto by = edge->sideways ? QPoint(0, reach) : QPoint(reach, 0);
		auto* before = PanelAt(event->pos() - by);
		auto* after = PanelAt(event->pos() + by);
		if (!before || !after)
			return;
		QMenu menu(this);
		auto add = [&](const char* text, std::function<void()> run) { QObject::connect(menu.addAction(text), &QAction::triggered, this, std::move(run), Qt::QueuedConnection); };
		const int a = before->area, b = after->area;
		const auto at = event->pos();
		auto part = [this, at](int area, bool wide) {
			const auto rect = RectOf(area);
			return wide ? double(at.x() - rect.x()) / rect.width() : double(at.y() - rect.y()) / rect.height();
		};
		if (edge->sideways)
			add("Vertical Split", [this, a, part] { Split(a, true, part(a, true)); });
		else
			add("Horizontal Split", [this, a, part] { Split(a, false, part(a, false)); });
		menu.addSeparator();
		add(edge->sideways ? "Join Up" : "Join Left", [this, a, b] { Join(b, a); });
		add(edge->sideways ? "Join Down" : "Join Right", [this, a, b] { Join(a, b); });
		menu.addSeparator();
		add("Swap Areas", [this, a, b] { Swap(a, b); });
		menu.exec(event->globalPos());
	}
}
