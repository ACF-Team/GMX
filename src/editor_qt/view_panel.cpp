#include "editor_qt/view_panel.h"

#include "editor/bounds.h"
#include "editor/pick.h"
#include "editor_qt/area_host.h"
#include "editor_qt/logic/menus.h"
#include "editor_qt/logic/pages.h"
#include "editor_qt/look.h"
#include "editor_qt/property_view.h"
#include "editor_qt/widgets.h"
#include "gmx/math/transform.h"

#include <QEasingCurve>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr double NearPlane = 1.0;
		constexpr std::size_t MostBoxes = 8000;
		/// More than these are only lines
		constexpr std::size_t MostSolid = 2000;
		constexpr const char* AxisNames[] = {"X", "Y", "Z"};
		constexpr Color AxisColors[] = {Color::AxisX, Color::AxisY, Color::AxisZ};

		/// Each edge's corners
		constexpr int BoxEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
		constexpr int BoxFaces[6][4] = {{0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}, {4, 5, 7, 6}, {0, 1, 3, 2}};

		/// Something over a view. A native one can't show through
		QColor Over(const Application& app, Color color)
		{
			const auto shown = Look::Get()(color);
			return app.makePicture ? Look::Solid(shown) : shown;
		}

		/// Lines and shapes as a camera sees them, nothing nearer than it draws
		class Projector
		{
		public:
			Projector(const Camera& camera, QSize size) : camera_(camera), size_(size), near_(camera.orthographic ? camera.cut ? camera.distance + *camera.cut : -1.0e12 : NearPlane) {}

			QPointF At(const Vector3d& point) const
			{
				const auto seen = camera_.See(point, size_.height());
				return {size_.width() / 2.0 + seen.x, size_.height() / 2.0 + seen.y};
			}

			double Depth(const Vector3d& point) const { return Dot(point - camera_.Position(), camera_.Forward()); }
			double Near() const { return near_; }

			std::optional<QLineF> Line(Vector3d a, Vector3d b) const
			{
				const double da = Depth(a) - near_, db = Depth(b) - near_;
				if (da < 0.0 && db < 0.0)
					return std::nullopt;
				if (da < 0.0)
					a = a + (b - a) * (da / (da - db));
				else if (db < 0.0)
					b = b + (a - b) * (db / (db - da));
				return QLineF(At(a), At(b));
			}

		private:
			const Camera& camera_;
			QSize size_;
			double near_;
		};
	}

	ViewCanvas::ViewCanvas(ViewPanel& panel) : QWidget(&panel), panel_(panel), shown_(panel.state.camera), moving_(new QVariantAnimation(this))
	{
		setMouseTracking(true);
		setFocusPolicy(Qt::ClickFocus);
		if (panel.app.makePicture)
			picture_ = panel.app.makePicture();
		if (picture_)
		{
			setAttribute(Qt::WA_NativeWindow);
			setAttribute(Qt::WA_PaintOnScreen);
			setAttribute(Qt::WA_NoSystemBackground);
		}
		else
			setAttribute(Qt::WA_OpaquePaintEvent);
		moving_->setStartValue(0.0);
		moving_->setEndValue(1.0);
		moving_->setEasingCurve(QEasingCurve::InOutQuad);
	}

	ViewCanvas::~ViewCanvas() = default;

	QPaintEngine* ViewCanvas::paintEngine() const
	{
		return picture_ ? nullptr : QWidget::paintEngine();
	}

	void ViewCanvas::Go()
	{
		const auto& to = panel_.state.camera;
		const int time = static_cast<int>(panel_.app.store.Number("smooth_view", 200.0));
		if (std::exchange(panel_.state.smooth, false) && time > 0 && !panel_.app.background && isVisible())
		{
			moving_->stop();
			moving_->disconnect(this);
			moving_->setDuration(time);
			QObject::connect(moving_, &QVariantAnimation::valueChanged, this, [this, from = shown_](const QVariant& part) {
				shown_ = Between(from, panel_.state.camera, part.toDouble());
				update();
			});
			moving_->start();
		}
		else if (moving_->state() != QAbstractAnimation::Running)
			shown_ = to;
		update();
	}

	void ViewCanvas::SetInset(int inset)
	{
		if (inset_ != inset)
		{
			inset_ = inset;
			update();
		}
	}

	void ViewCanvas::Changed()
	{
		moving_->stop();
		shown_ = panel_.state.camera;
		update();
		panel_.app.editor.Tell(Editor::What::View);
	}

	void ViewCanvas::resizeEvent(QResizeEvent*)
	{
		panel_.state.width = std::max(1, width());
		panel_.state.height = std::max(1, height());
	}

	void ViewCanvas::DrawGrid(QPainter& painter) const
	{
		const auto& look = Look::Get();
		const auto& state = panel_.state;
		if (!state.overlays || (!state.grid && !state.axes))
			return;
		const double units = shown_.UnitsPerPixel(height());
		double fine = panel_.app.editor.grid;
		while (fine / units < look.Px(16))
			fine *= 2.0;
		const double coarse = fine * 8.0;
		const Projector projector(shown_, size());
		const auto side = shown_.LooksFrom();
		// the two axes the grid lies along
		std::size_t a = 0, b = 1;
		if (side && *side != Viewpoint::Top && *side != Viewpoint::Bottom)
		{
			a = *side == Viewpoint::Front || *side == Viewpoint::Back ? 0 : 1;
			b = 2;
		}
		const bool flat = side && shown_.orthographic;
		const double whole = std::hypot(width(), height()) * units * (flat ? 0.5 : 2.0);
		auto lines = [&](std::size_t along, std::size_t across, double step, Color color) {
			// far away the fine ones would run into each other
			const double reach = !flat && step < coarse ? whole * 0.25 : whole;
			painter.setPen(QPen(look(color), 1.0));
			QList<QLineF> drawn;
			const double middle = shown_.target[across];
			for (double at = std::ceil((middle - reach) / step) * step; at <= middle + reach; at += step)
			{
				if (std::abs(at) < step * 0.001)
					continue;
				Vector3d from, to;
				from[across] = to[across] = at;
				from[along] = shown_.target[along] - reach;
				to[along] = shown_.target[along] + reach;
				if (flat)
				{
					// on what they lie on, never cut away
					const std::size_t other = 3 - a - b;
					from[other] = to[other] = shown_.target[other] + (shown_.cut ? shown_.Forward()[other] * (*shown_.cut + 1.0) : 0.0);
				}
				if (auto line = projector.Line(from, to))
				{
					if (flat)
						line = QLineF(std::round(line->x1()) + 0.5, std::round(line->y1()) + 0.5, std::round(line->x2()) + 0.5, std::round(line->y2()) + 0.5);
					drawn.push_back(*line);
				}
			}
			painter.drawLines(drawn);
		};
		if (state.grid)
		{
			for (auto [step, color] : {std::pair(fine, Color::ViewLineFine), std::pair(coarse, Color::ViewLine)})
			{
				lines(a, b, step, color);
				lines(b, a, step, color);
			}
		}
		if (state.axes)
		{
			for (auto axis : {a, b})
			{
				Vector3d from, to;
				from[axis] = shown_.target[axis] - whole;
				to[axis] = shown_.target[axis] + whole;
				if (flat && shown_.cut)
				{
					const std::size_t other = 3 - a - b;
					from[other] = to[other] = shown_.target[other] + shown_.Forward()[other] * (*shown_.cut + 1.0);
				}
				painter.setPen(QPen(look(AxisColors[axis]), flat ? 1.0 : 1.5));
				if (const auto line = projector.Line(from, to))
					painter.drawLine(flat ? QLineF(std::round(line->x1()) + 0.5, std::round(line->y1()) + 0.5, std::round(line->x2()) + 0.5, std::round(line->y2()) + 0.5) : *line);
			}
		}
	}

	void ViewCanvas::DrawObjects(QPainter& painter) const
	{
		struct Found
		{
			ObjectPtr object;
			Box world;
			double depth;
			double size;
		};
		const auto& look = Look::Get();
		const auto& editor = panel_.app.editor;
		const Projector projector(shown_, size());
		const auto forward = shown_.Forward(), from = shown_.Position();
		const double units = shown_.UnitsPerPixel(height());
		std::vector<Found> found;
		for (auto& seen : editor.Places().In(shown_.Sees(width(), height())))
		{
			const auto world = editor.Places().BoundsOf(seen.object->id);
			const double radius = Length(world.Size()) * 0.5, depth = Dot(world.Centre() - from, forward);
			const double pixel = shown_.orthographic ? units : units * std::max(depth - radius, NearPlane) / shown_.distance;
			if (radius >= pixel * 1.5)
				found.push_back({std::move(seen.object), world, depth, radius / pixel});
		}
		if (found.size() > MostBoxes)
		{
			std::ranges::nth_element(found, found.begin() + MostBoxes, std::ranges::greater(), &Found::size);
			found.resize(MostBoxes);
		}
		std::unordered_map<Id, bool> folders;
		std::erase_if(found, [&](const Found& each) {
			const auto& object = *each.object;
			if (object.hidden || !object.folder)
				return object.hidden;
			auto [folder, added] = folders.try_emplace(object.folder, false);
			if (added)
				folder->second = editor.IsHidden(object);
			return folder->second;
		});
		std::ranges::sort(found, std::ranges::greater(), &Found::depth);

		const bool solid = panel_.state.shading != Shading::Wireframe && found.size() <= MostSolid;
		const auto line = look(Color::ViewObject), selected = look(Color::ViewSelected);
		const QColor fill = look(Color::ViewBack);
		QList<QLineF> marked;
		QList<QLineF> lines;
		// smooth lines take too long for thousands
		painter.setRenderHint(QPainter::Antialiasing, !shown_.LooksFrom() && found.size() <= MostSolid);
		for (const auto& each : found)
		{
			Vector3d corners[8];
			bool whole = true;
			// a box around it that isn't turned with it, for a big mesh
			const auto& shape = each.object->shape;
			const auto* mesh = std::get_if<MeshPtr>(&shape);
			const bool turned = each.object->placement.angles != Vector3d{} && mesh && *mesh && (*mesh)->VertexCount() <= 1000;
			const auto own = turned ? OwnBoundsOf(*each.object) : each.world;
			const auto matrix = MatrixOf(each.object->placement);
			for (int i = 0; i < 8; ++i)
			{
				corners[i] = turned ? math::VectorTransform(own.Corner(i), matrix) : own.Corner(i);
				whole = whole && projector.Depth(corners[i]) > projector.Near();
			}
			const bool sized = !std::holds_alternative<std::monostate>(shape);
			const bool on = editor.selection.Has(each.object->id);
			const bool trigger = each.object->entity && each.object->entity->classname.Str().starts_with("trigger");
			if (solid && whole && sized && !trigger)
			{
				const auto middle = each.world.Centre();
				painter.setPen(Qt::NoPen);
				for (const auto& face : BoxFaces)
				{
					const auto at = (corners[face[0]] + corners[face[2]]) * 0.5;
					auto normal = Cross(corners[face[1]] - corners[face[0]], corners[face[3]] - corners[face[0]]);
					if (Dot(normal, at - middle) < 0.0)
						normal = -normal;
					if (Dot(normal, shown_.orthographic ? forward : at - from) >= 0.0)
						continue;
					const double light = 0.86 + 0.24 * Dot(normal / std::max(Length(normal), 1.0e-12), Vector3d{-0.36, -0.48, 0.8});
					QPointF points[4];
					for (int i = 0; i < 4; ++i)
						points[i] = projector.At(corners[face[i]]);
					painter.setBrush(QColor::fromRgbF(std::clamp(fill.redF() * float(light), 0.0f, 1.0f), std::clamp(fill.greenF() * float(light), 0.0f, 1.0f),
						std::clamp(fill.blueF() * float(light), 0.0f, 1.0f)));
					painter.drawPolygon(points, 4);
				}
				painter.setBrush(Qt::NoBrush);
			}
			lines.clear();
			for (const auto& edge : BoxEdges)
			{
				if (solid && whole && sized && !trigger)
				{
					// only edges of faces that show
					bool shows = false;
					for (const auto& face : BoxFaces)
					{
						if (std::ranges::find(face, edge[0]) == std::end(face) || std::ranges::find(face, edge[1]) == std::end(face))
							continue;
						const auto at = (corners[face[0]] + corners[face[2]]) * 0.5;
						const auto out = at - each.world.Centre();
						shows = shows || Dot(out, shown_.orthographic ? forward : at - from) < 0.0;
					}
					if (!shows)
						continue;
				}
				if (auto drawn = projector.Line(corners[edge[0]], corners[edge[1]]))
					lines.push_back(*drawn);
			}
			if (on)
			{
				marked += lines;
				continue;
			}
			painter.setPen(QPen(trigger ? selected.darker(125) : line, 1.0));
			painter.drawLines(lines);
		}
		painter.setPen(QPen(selected, 2.0, Qt::SolidLine, Qt::RoundCap));
		painter.drawLines(marked);
	}

	QPointF ViewCanvas::AxesMiddle() const
	{
		const auto& look = Look::Get();
		return QPointF(width() - inset_ - look.Px(10 + 46), look.Px(44 + 46));
	}

	std::vector<ViewCanvas::Ball> ViewCanvas::Balls() const
	{
		const auto middle = AxesMiddle();
		const double length = Look::Get().Px(32);
		std::vector<Ball> balls;
		for (int axis = 0; axis < 3; ++axis)
		{
			for (bool front : {true, false})
			{
				Vector3d along;
				along[static_cast<std::size_t>(axis)] = front ? 1.0 : -1.0;
				balls.push_back({middle + QPointF(Dot(along, shown_.Right()), -Dot(along, shown_.Up())) * length, Dot(along, shown_.Forward()), axis, front});
			}
		}
		std::ranges::stable_sort(balls, std::ranges::greater(), &Ball::depth);
		return balls;
	}

	int ViewCanvas::ToolCount() const
	{
		return height() >= Look::Get().Px(600) ? 3 : 0;
	}

	QRect ViewCanvas::ToolAt(int i) const
	{
		const auto& look = Look::Get();
		return {width() - inset_ - look.Px(10 + 30), look.Px(44 + 92 + 6 + i * 34), look.Px(30), look.Px(30)};
	}

	void ViewCanvas::DrawOverlay(QPainter& painter) const
	{
		const auto& look = Look::Get();
		const auto& state = panel_.state;
		if (!state.overlays)
			return;
		painter.setRenderHint(QPainter::Antialiasing);
		if (state.text)
		{
			QStringList lines{Q(shown_.Name())};
			if (const auto cut = shown_.CutName(); !cut.empty())
				lines.push_back(Q(cut));
			else if (const auto* active = panel_.app.editor.Active(); active && !short_)
				lines.push_back(Q(PathOf(panel_.app.editor, *active)));
			const int left = look.Px(12);
			int y = look.Px(46);
			for (const auto& text : lines)
			{
				const QRect line(left, y, std::max(0, width() - inset_ - left - look.Px(110)), look.Px(19));
				auto shadow = QColor(0, 0, 0, 110);
				for (const auto& by : {QPoint(1, 1), QPoint(0, 1), QPoint(-1, 0), QPoint(1, 0), QPoint(0, 2)})
					look.Text(painter, line.translated(by), text, shadow);
				look.Text(painter, line, text, look(Color::ViewText));
				y += look.Px(19);
			}
		}
		if (width() < look.Px(200) || height() < look.Px(150))
			return;
		const auto middle = AxesMiddle();
		const double size = look.Px(9);
		for (const auto& ball : Balls())
		{
			const auto color = look(AxisColors[ball.axis]);
			if (ball.front)
			{
				painter.setPen(QPen(color, look.Px(2)));
				painter.drawLine(middle, ball.at);
			}
			const bool hot = over_ == ball.axis * 2 + !ball.front;
			painter.setPen(QPen(hot ? look(Color::ViewText) : color, 1.5 * look.Scale()));
			painter.setBrush(ball.front ? color : look(Color::AxisBack));
			painter.drawEllipse(ball.at, size, size);
			if (ball.front)
			{
				painter.setFont(look.Font(true, 11.0));
				painter.setPen(look(Color::ViewText));
				painter.drawText(QRectF(ball.at.x() - size, ball.at.y() - size, size * 2.0, size * 2.0), Qt::AlignCenter, AxisNames[ball.axis]);
			}
		}
		painter.setBrush(Qt::NoBrush);
		constexpr const char* icons[] = {"zoom", "hand", "perspective"};
		for (int i = 0; i < ToolCount(); ++i)
		{
			const auto place = ToolAt(i);
			auto fill = look(over_ == 10 + i ? Color::ButtonHover : Color::Button);
			painter.setRenderHint(QPainter::Antialiasing, false);
			painter.fillRect(place, look(Color::Line));
			painter.fillRect(place.adjusted(1, 1, -1, -1), fill);
			const int icon = look.Px(16);
			look.Icon(painter, icons[i], QRect(place.x() + (place.width() - icon) / 2, place.y() + (place.height() - icon) / 2, icon, icon), look(Color::Text));
		}
	}

	void ViewCanvas::paintEvent(QPaintEvent*)
	{
		if (picture_)
		{
			const double scale = devicePixelRatioF();
			const QSize pixels(static_cast<int>(width() * scale), static_cast<int>(height() * scale));
			QImage overlay(pixels, QImage::Format_ARGB32_Premultiplied);
			overlay.setDevicePixelRatio(scale);
			overlay.fill(Qt::transparent);
			{
				QPainter painter(&overlay);
				DrawOverlay(painter);
			}
			if (overlay != overlay_)
			{
				overlay_ = std::move(overlay);
				++version_;
			}
			picture_->Draw({reinterpret_cast<void*>(winId()), pixels.width(), pixels.height(), shown_, panel_.state.shading, reinterpret_cast<const std::uint32_t*>(overlay_.constBits()), version_});
			return;
		}
		QPainter painter(this);
		painter.fillRect(rect(), Look::Get()(Color::ViewBack));
		DrawGrid(painter);
		DrawObjects(painter);
		DrawOverlay(painter);
	}

	void ViewCanvas::Pick(const QPointF& at, bool add)
	{
		auto& editor = panel_.app.editor;
		const auto ray = shown_.RayAt(at.x() - width() / 2.0, at.y() - height() / 2.0, height());
		PickChoice choice;
		// curves are easier to hit than they're wide
		const double units = shown_.UnitsPerPixel(height());
		choice.reach = shown_.orthographic ? units * 5.0 : 0.0;
		choice.slope = shown_.orthographic ? 0.0 : units * 5.0 / shown_.distance;
		const auto hit = gmx::editor::Pick(editor.Map(), editor.Places(), ray, choice);
		if (hit.object || !add)
			editor.Select(hit.object ? hit.object->id : Id{}, add);
	}

	void ViewCanvas::mousePressEvent(QMouseEvent* event)
	{
		panel_.app.SetCurrent(&panel_);
		const auto at = event->position();
		last_ = event->globalPosition();
		pressed_ = at;
		if (event->button() == Qt::MiddleButton)
			drag_ = event->modifiers() & Qt::ShiftModifier ? Drag::Pan : event->modifiers() & Qt::ControlModifier ? Drag::Zoom : Drag::Turn;
		else if (event->button() == Qt::LeftButton)
		{
			drag_ = Drag::Click;
			if (over_ >= 10)
			{
				drag_ = over_ == 10 ? Drag::Zoom : over_ == 11 ? Drag::Pan : Drag::None;
				if (over_ == 12)
					panel_.app.Run("view.perspective");
			}
			else if (QLineF(at, AxesMiddle()).length() < Look::Get().Px(46))
				drag_ = Drag::Axes;
		}
	}

	void ViewCanvas::mouseMoveEvent(QMouseEvent* event)
	{
		panel_.app.SetCurrent(&panel_);
		const auto at = event->position();
		if (event->buttons() == Qt::NoButton)
		{
			int over = -1;
			for (const auto& ball : Balls())
			{
				if (QLineF(at, ball.at).length() <= Look::Get().Px(10))
					over = ball.axis * 2 + !ball.front;
			}
			for (int i = 0; i < ToolCount(); ++i)
			{
				if (ToolAt(i).contains(at.toPoint()))
					over = 10 + i;
			}
			if (over != over_)
			{
				over_ = over;
				update();
				constexpr const char* names[] = {"Zoom View", "Move View", "Perspective/Orthographic"};
				if (over >= 10)
				{
					const auto place = ToolAt(over - 10);
					ShowTip({mapToGlobal(place.topLeft()), place.size()}, names[over - 10], over == 12 ? KeyTextOf(panel_.app, "view.perspective") : QString());
				}
				else
					HideTip();
			}
			return;
		}
		if (drag_ == Drag::None || drag_ == Drag::Click)
			return;
		const auto global = event->globalPosition();
		const auto by = global - last_;
		if (drag_ == Drag::Axes && QLineF(at, pressed_).length() < 4.0 && by.manhattanLength() < 4.0)
			return;
		last_ = global;
		auto& camera = panel_.state.camera;
		if (drag_ == Drag::Pan)
			camera.Pan(by.x(), by.y(), height());
		else if (drag_ == Drag::Zoom)
			camera.Zoom(std::pow(1.01, by.y()), pressed_.x() - width() / 2.0, pressed_.y() - height() / 2.0, height());
		else
		{
			drag_ = Drag::Turn;
			camera.Turn(by.x(), by.y());
		}
		Changed();
		// a real mouse comes back in at the other side
		if (event->spontaneous() && !rect().contains(at.toPoint()))
		{
			QPoint to(((static_cast<int>(at.x()) % width()) + width()) % width(), ((static_cast<int>(at.y()) % height()) + height()) % height());
			QCursor::setPos(mapToGlobal(to));
			last_ = mapToGlobal(QPointF(to));
		}
	}

	void ViewCanvas::mouseReleaseEvent(QMouseEvent* event)
	{
		const auto drag = std::exchange(drag_, Drag::None);
		if (event->button() == Qt::RightButton)
		{
			QMenu menu(this);
			FillMenu(menu, panel_.app, ObjectMenu(panel_.app.editor.mode));
			menu.exec(event->globalPosition().toPoint());
		}
		if (event->button() != Qt::LeftButton)
			return;
		if (drag == Drag::Click && QLineF(event->position(), pressed_).length() < 4.0)
			Pick(event->position(), event->modifiers() & Qt::ShiftModifier);
		if (drag != Drag::Axes)
			return;
		// the nearest one is on top
		int picked = -1;
		for (const auto& ball : Balls())
		{
			if (QLineF(event->position(), ball.at).length() <= Look::Get().Px(10))
				picked = ball.axis * 2 + !ball.front;
		}
		if (picked < 0)
			return;
		constexpr Viewpoint sides[] = {Viewpoint::Right, Viewpoint::Left, Viewpoint::Back, Viewpoint::Front, Viewpoint::Top, Viewpoint::Bottom};
		constexpr const char* commands[] = {"view.right", "view.left", "view.back", "view.front", "view.top", "view.bottom"};
		// again for the other side
		if (panel_.state.camera.LooksFrom() == sides[picked])
			picked ^= 1;
		panel_.app.Run(commands[picked]);
	}

	void ViewCanvas::wheelEvent(QWheelEvent* event)
	{
		panel_.app.SetCurrent(&panel_);
		// Alt turns it sideways
		const auto delta = event->angleDelta();
		double notches = (delta.y() != 0 ? delta.y() : delta.x()) / 120.0;
		if (notches == 0.0)
			return;
		auto& editor = panel_.app.editor;
		auto& camera = panel_.state.camera;
		const auto at = event->position();
		if (event->modifiers() & Qt::AltModifier)
		{
			if (!camera.orthographic)
				return;
			double step = editor.grid;
			while (step / camera.UnitsPerPixel(height()) < 4.0)
				step *= 2.0;
			camera.MoveThrough(notches > 0.0 ? std::max(1, static_cast<int>(notches)) : std::min(-1, static_cast<int>(notches)), step, editor.Places().Bounds());
		}
		else if (event->modifiers() & Qt::ControlModifier)
			camera.Pan(notches * 40.0, 0.0, height());
		else if (event->modifiers() & Qt::ShiftModifier)
			camera.Pan(0.0, notches * 40.0, height());
		else
		{
			if (panel_.app.store.Is("invert_zoom", false))
				notches = -notches;
			const bool toMouse = panel_.app.store.Is("zoom_to_mouse", true);
			camera.Zoom(std::pow(1.2, -notches), toMouse ? at.x() - width() / 2.0 : 0.0, toMouse ? at.y() - height() / 2.0 : 0.0, height());
		}
		Changed();
	}

	void ViewCanvas::leaveEvent(QEvent*)
	{
		HideTip();
		if (over_ != -1)
		{
			over_ = -1;
			update();
		}
	}

	/// A view's menus and buttons, as many as there's room for
	class ViewPanel::Header : public QWidget
	{
	public:
		Header(ViewPanel& panel, Button* kind) : QWidget(&panel), panel_(panel), kind_(kind)
		{
			kind_->setParent(this);
			Make();
		}

		void Update()
		{
			if (mode_ != panel_.app.editor.mode)
				return Make();
			for (const auto& [button, command] : commands_)
				button->SetOn(IsOn(command));
			orientation_->SetText(Q(panel_.app.editor.orientation));
		}

	protected:
		// over its own view, not the one the mouse was last over
		bool IsOn(const std::string& command) const
		{
			auto& editor = panel_.app.editor;
			auto* was = std::exchange(editor.view, &panel_.state);
			const bool on = editor.commands.IsOn(command);
			editor.view = was;
			return on;
		}

		Button* Add(std::vector<QWidget*>& to, Button* button)
		{
			to.push_back(button);
			button->setParent(this);
			button->show();
			return button;
		}

		Button* AddCommand(QWidget* parent, const std::string& command)
		{
			auto* button = CommandButton(parent, panel_.app, command, false);
			button->clicked = [this, command] {
				panel_.app.SetCurrent(&panel_);
				panel_.app.Run(command);
			};
			button->setEnabled(panel_.app.editor.commands.Find(command)->run != nullptr);
			commands_.emplace_back(button, command);
			return button;
		}

		QWidget* Joined(const std::vector<std::string>& commands)
		{
			auto* row = new QWidget(this);
			auto* layout = new QHBoxLayout(row);
			layout->setContentsMargins(0, 0, 0, 0);
			layout->setSpacing(0);
			for (const auto& command : commands)
			{
				auto* button = AddCommand(row, command);
				button->setFixedSize(button->sizeHint());
				if (layout->count())
					button->JoinLeft();
				layout->addWidget(button);
			}
			row->show();
			return row;
		}

		void Make()
		{
			for (auto* part : {&left_, &menus_, &middle_, &right_, &shading_})
			{
				for (auto* widget : *part)
				{
					if (widget != kind_)
					{
						widget->hide();
						widget->deleteLater();
					}
				}
				part->clear();
			}
			commands_.clear();
			auto& editor = panel_.app.editor;
			mode_ = editor.mode;
			const bool edit = mode_ == Mode::Edit;
			left_.push_back(kind_);
			auto* mode = Add(left_, new Button(this, edit ? "mesh" : "object", edit ? "Edit Mode" : "Object Mode", true));
			mode->menu = [this](QMenu& menu) { FillMenu(menu, panel_.app, {{"mode.object", {}, {}}, {"mode.edit", {}, {}}}); };
			SetTip(*mode, "Mode", KeyTextOf(panel_.app, "mode.edit"));
			if (edit)
				left_.push_back(Joined({"mesh.vertices", "mesh.edges", "mesh.faces"}));
			for (const auto& item : ViewMenus(mode_))
			{
				auto* button = Add(menus_, new Button(this, {}, Q(item.text), false, Button::Style::Menu));
				button->menu = [this, items = item.items](QMenu& menu) {
					panel_.app.SetCurrent(&panel_);
					FillMenu(menu, panel_.app, items);
				};
			}
			hamburger_ = new Button(this, "menu");
			hamburger_->menu = [this](QMenu& menu) {
				panel_.app.SetCurrent(&panel_);
				FillMenu(menu, panel_.app, ViewMenus(mode_));
			};
			menus_.push_back(hamburger_);

			orientation_ = Add(middle_, new Button(this, "global_axes", Q(editor.orientation), true));
			SetTip(*orientation_, "Transform Orientations", ",");
			orientation_->menu = [this](QMenu& menu) { Choices(menu, {"Global", "Local", "Normal", "View"}, panel_.app.editor.orientation); };
			auto* pivot = Add(middle_, new Button(this, "pivot", {}, true));
			SetTip(*pivot, "Pivot Point", ".");
			pivot->menu = [this](QMenu& menu) {
				Choices(menu, {"Bounding Box Center", "3D Cursor", "Individual Origins", "Median Point", "Active Element"}, panel_.app.editor.pivot);
			};

			Add(right_, AddCommand(this, "view.walk"));
			auto* overlays = Add(right_, new Button(this, "overlays", {}, true));
			SetTip(*overlays, "Viewport Overlays");
			overlays->menu = [this](QMenu& menu) {
				panel_.app.SetCurrent(&panel_);
				FillMenu(menu, panel_.app, {{"view.overlays", {}, {}}, {}, {"view.grid", {}, {}}, {"view.axes", {}, {}}, {"view.text", {}, {}}});
			};
			if (edit)
				Add(right_, AddCommand(this, "mesh.xray"));
			shading_.push_back(Joined({"view.wireframe", "view.solid", "view.textured", "view.lit"}));
			for (const auto& [button, command] : commands_)
				button->SetOn(IsOn(command));
			Place();
		}

		void Choices(QMenu& menu, const QStringList& names, std::string& now)
		{
			for (const auto& name : names)
			{
				auto* action = menu.addAction(name);
				if (name.toStdString() == now)
					action->setIcon(Look::Get().IconOf("check"));
				QObject::connect(action, &QAction::triggered, this, [this, name, &now] {
					now = name.toStdString();
					panel_.app.editor.Tell(Editor::What::Tools);
				});
			}
		}

		static int WidthOf(const std::vector<QWidget*>& widgets, int gap)
		{
			int width = 0;
			for (const auto* widget : widgets)
				width += widget->sizeHint().width() + gap;
			return width;
		}

		void Place()
		{
			const auto& look = Look::Get();
			const int gap = look.Px(6), tall = look.Px(24), top = (height() - tall) / 2;
			int room = width() - gap;
			std::vector<QWidget*> names(menus_.begin(), menus_.end() - 1);
			auto take = [&](const std::vector<QWidget*>& widgets, bool fits) {
				const int wide = WidthOf(widgets, gap);
				const bool shown = fits && wide <= room;
				room -= shown ? wide : 0;
				for (auto* widget : widgets)
					widget->setVisible(shown);
				return shown;
			};
			// the shading buttons and the menus go last
			const int menus = WidthOf(names, 0) + gap;
			take(left_, true);
			const bool named = WidthOf(shading_, gap) + menus <= room;
			room -= named ? menus : WidthOf({hamburger_}, gap);
			for (auto* widget : names)
				widget->setVisible(named);
			hamburger_->setVisible(!named && room > 0);
			take(shading_, true);
			const bool wide = width() >= look.Px(900);
			take(right_, wide);
			take(middle_, wide);

			int x = gap;
			auto put = [&](QWidget* widget, int after) {
				if (widget->isHidden())
					return;
				widget->setGeometry(x, top, widget->sizeHint().width(), tall);
				x += widget->width() + after;
			};
			for (auto* widget : left_)
				put(widget, gap);
			for (auto* widget : names)
				put(widget, 0);
			put(hamburger_, gap);
			const int leftEnd = x;
			int rightWidth = 0;
			for (const auto* part : {&right_, &shading_})
			{
				if (!part->front()->isHidden())
					rightWidth += WidthOf(*part, gap);
			}
			x = std::max(leftEnd, width() - rightWidth);
			const int rightStart = x;
			for (const auto* part : {&right_, &shading_})
			{
				for (auto* widget : *part)
					put(widget, gap);
			}
			x = leftEnd + (rightStart - leftEnd - WidthOf(middle_, gap)) / 2;
			for (auto* widget : middle_)
				put(widget, gap);
		}

		void resizeEvent(QResizeEvent*) override { Place(); }
		void paintEvent(QPaintEvent*) override { QPainter(this).fillRect(rect(), Over(panel_.app, Color::ViewHeader)); }
		// not through to the view
		void mousePressEvent(QMouseEvent*) override {}
		void contextMenuEvent(QContextMenuEvent* event) override
		{
			panel_.app.SetCurrent(&panel_);
			QMenu menu(this);
			FillMenu(menu, panel_.app, AreaMenu());
			menu.exec(event->globalPos());
		}

	private:
		ViewPanel& panel_;
		Button* kind_;
		Button* orientation_ = nullptr;
		Button* hamburger_ = nullptr;
		Mode mode_ = Mode::Object;
		std::vector<QWidget*> left_;
		std::vector<QWidget*> menus_;
		std::vector<QWidget*> middle_;
		std::vector<QWidget*> right_;
		std::vector<QWidget*> shading_;
		std::vector<std::pair<Button*, std::string>> commands_;
	};

	/// The last operation's settings
	class ViewPanel::Operation : public QWidget
	{
	public:
		explicit Operation(ViewPanel& panel) : QWidget(&panel), panel_(panel)
		{
			const auto& look = Look::Get();
			auto* layout = new QVBoxLayout(this);
			layout->setContentsMargins(look.Px(10), look.Px(3), look.Px(10), look.Px(4));
			view_ = new PropertyView(this, false, 74);
			view_->resized = [this] { Place(); };
			layout->addWidget(view_);
			hide();
		}

		void Update(bool shown)
		{
			auto panel = shown ? LastOperation(panel_.app.editor) : std::nullopt;
			if (panel)
			{
				view_->Show({}, {std::move(*panel)});
				Place();
			}
			setVisible(panel.has_value());
		}

		void Place()
		{
			const auto& look = Look::Get();
			layout()->activate();
			const int tall = sizeHint().height();
			setGeometry(look.Px(12), panel_.height() - look.Px(12) - tall, look.Px(268), tall);
		}

	protected:
		void paintEvent(QPaintEvent*) override { QPainter(this).fillRect(rect(), Over(panel_.app, Color::Overlay)); }
		void mousePressEvent(QMouseEvent*) override {}

	private:
		ViewPanel& panel_;
		PropertyView* view_;
	};

	ViewPanel::ViewPanel(Application& app, AreaHost& host, int area, const std::string& text) : Panel(app, host, area), state(ViewState::Parse(text))
	{
		canvas_ = new ViewCanvas(*this);
		operation_ = new Operation(*this);
		header_ = new Header(*this, KindButton(this));
		if (!app.editor.view)
			app.editor.view = &state;
	}

	ViewPanel::~ViewPanel()
	{
		if (app.editor.view == &state)
			app.editor.view = nullptr;
	}

	int ViewPanel::HeaderHeight()
	{
		return Look::Get().Px(34);
	}

	void ViewPanel::resizeEvent(QResizeEvent*)
	{
		canvas_->setGeometry(rect());
		header_->setGeometry(0, 0, width(), HeaderHeight());
		operation_->Place();
	}

	void ViewPanel::enterEvent(QEnterEvent* event)
	{
		Panel::enterEvent(event);
		app.editor.view = &state;
	}

	void ViewPanel::Tell(Editor::What)
	{
		header_->Update();
		canvas_->Go();
	}

	void ViewPanel::SetOperation(bool shown)
	{
		operation_->Update(shown);
	}

	std::vector<std::string_view> ViewPanel::Places() const
	{
		return {"3D View", app.editor.mode == Mode::Edit ? "Mesh" : "Object Mode", "Window"};
	}

	Sidebar::Sidebar(Application& app, AreaHost& host) : QWidget(&host), app_(app)
	{
		scroll_ = new QScrollArea(this);
		scroll_->setFrameShape(QFrame::NoFrame);
		scroll_->setWidgetResizable(true);
		scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		scroll_->viewport()->setAutoFillBackground(false);
		view_ = new PropertyView(nullptr, false, 96);
		view_->resized = [this] { Fit(); };
		scroll_->setWidget(view_);
		view_->setAutoFillBackground(false);
	}

	void Sidebar::Show(ViewPanel& top, const QRect& group)
	{
		top_ = &top;
		group_ = group;
		Fill();
		show();
		raise();
	}

	void Sidebar::Fill()
	{
		if (!top_)
			return;
		// the View tab is about the view the mouse was over
		auto* view = top_;
		for (auto* each : views)
			view = &each->state == app_.editor.view ? each : view;
		view_->Show({}, SidebarPanels(app_.editor, view->state, top_->state.sidebarTab));
		Fit();
	}

	void Sidebar::Fit()
	{
		if (!top_)
			return;
		const auto& look = Look::Get();
		const int wide = std::min(look.Px(236), group_.width());
		// not over the menus of the view under it, unless there's hardly any room
		const int above = top_->height() - ViewPanel::HeaderHeight(), whole = std::max(0, group_.height() - ViewPanel::HeaderHeight());
		const int most = above >= look.Px(200) ? above : whole;
		if (view_->layout())
			view_->layout()->activate();
		const int inside = view_->sizeHint().height();
		const int least = look.Px(3 * 58 + 8);
		const int tall = std::min(most, std::max(least, inside + look.Px(18)));
		const QRect to(group_.right() + 1 - wide, group_.y() + ViewPanel::HeaderHeight(), wide, tall);
		if (geometry() != to)
			setGeometry(to);
		scroll_->setGeometry(look.Px(10), look.Px(8), wide - look.Px(40), std::max(0, tall - look.Px(8)));
	}

	QRect Sidebar::TabAt(int i) const
	{
		const auto& look = Look::Get();
		return {width() - look.Px(24), look.Px(i * 58), look.Px(24), look.Px(58)};
	}

	void Sidebar::paintEvent(QPaintEvent*)
	{
		const auto& look = Look::Get();
		QPainter painter(this);
		painter.fillRect(rect(), Over(app_, Color::Overlay));
		if (!top_)
			return;
		constexpr const char* names[] = {"Item", "Tool", "View"};
		for (int i = 0; i < 3; ++i)
		{
			const bool on = top_->state.sidebarTab == i;
			const auto place = TabAt(i);
			if (on)
				painter.fillRect(place, look(Color::Field));
			painter.save();
			painter.translate(place.right() + 1, place.top());
			painter.rotate(90.0);
			look.Text(painter, {0, 0, place.height(), place.width()}, names[i], look(on ? Color::Text : Color::Dim), Qt::AlignHCenter);
			painter.restore();
		}
	}

	void Sidebar::mousePressEvent(QMouseEvent* event)
	{
		for (int i = 0; i < 3; ++i)
		{
			if (event->button() != Qt::LeftButton || !TabAt(i).contains(event->position().toPoint()))
				continue;
			for (auto* view : views)
				view->state.sidebarTab = i;
			Fill();
			update();
			app_.editor.Tell(Editor::What::View);
		}
	}

	void Sidebar::enterEvent(QEnterEvent*)
	{
		app_.SetCurrent(top_);
	}
}
