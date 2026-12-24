#include "editor_qt/view_panel.h"

#include "editor_qt/area_host.h"
#include "editor_qt/drag.h"
#include "editor_qt/logic/gizmo.h"
#include "editor_qt/logic/live_meshes.h"
#include "editor_qt/logic/menus.h"
#include "editor_qt/logic/navigate.h"
#include "editor_qt/logic/pages.h"
#include "editor_qt/logic/sculpt_mode.h"
#include "editor_qt/look.h"
#include "editor_qt/property_view.h"
#include "editor_qt/widgets.h"

#include <QEasingCurve>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabletEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr double NearPlane = 1.0;
		constexpr const char* AxisNames[] = {"X", "Y", "Z"};
		constexpr Color AxisColors[] = {Color::AxisX, Color::AxisY, Color::AxisZ};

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
		flying_ = new QTimer(this);
		flying_->setTimerType(Qt::PreciseTimer);
		flying_->setInterval(4);
		QObject::connect(flying_, &QTimer::timeout, this, [this] { FlyOn(); });
	}

	ViewCanvas::~ViewCanvas() = default;

	QPaintEngine* ViewCanvas::paintEngine() const
	{
		return picture_ ? nullptr : QWidget::paintEngine();
	}

	Pointer ViewCanvas::At(const QPointF& at, Qt::KeyboardModifiers modifiers) const
	{
		const auto from = FromMiddle(at);
		return {&panel_.state, from.x(), from.y(), modifiers.testFlag(Qt::ControlModifier), modifiers.testFlag(Qt::ShiftModifier), modifiers.testFlag(Qt::AltModifier), pressure_};
	}

	Pointer ViewCanvas::At(const QMouseEvent& event) const
	{
		return At(event.position() + wrapped_, event.modifiers());
	}

	bool ViewCanvas::Runs() const
	{
		return panel_.app.editor.RunningIn() == &panel_.state;
	}

	void ViewCanvas::FollowRunning()
	{
		if (Runs() == running_)
			return;
		running_ = !running_;
		wrapped_ = {};
		if (running_)
		{
			HideTip();
			setFocus();
			grabMouse();
			return;
		}
		drag_ = Drag::None;
		releaseMouse();
		MouseDrag::End();
	}

	bool ViewCanvas::Give(OperationInput::Kind kind, const Pointer& at, Qt::MouseButton button, double notches)
	{
		OperationInput input;
		input.kind = kind;
		input.at = at;
		input.button = button == Qt::LeftButton ? OperationInput::Button::Left : button == Qt::RightButton ? OperationInput::Button::Right : button == Qt::MiddleButton ? OperationInput::Button::Middle : OperationInput::Button::None;
		input.notches = notches;
		const bool taken = panel_.app.editor.Input(input);
		FollowRunning();
		return taken;
	}

	void ViewCanvas::Go()
	{
		FollowRunning();
		if (const auto shape = panel_.app.editor.mode == Mode::Sculpt ? Qt::CrossCursor : Qt::ArrowCursor; !fly_ && cursor().shape() != shape)
			setCursor(shape);
		still_.start();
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
		still_.start();
		moving_->stop();
		shown_ = panel_.state.camera;
		update();
		panel_.app.editor.Tell(Editor::What::View);
	}

	void ViewCanvas::resizeEvent(QResizeEvent*)
	{
		still_.start();
		panel_.state.width = std::max(1, width());
		panel_.state.height = std::max(1, height());
		panel_.state.scale = Look::Get().Scale();
	}

	std::vector<ShapeLine> ViewCanvas::Grid() const
	{
		const auto& look = Look::Get();
		GridColors colors{look(Color::ViewLineFine).rgba(), look(Color::ViewLine).rgba(), {}};
		for (int i = 0; i < 3; ++i)
			colors.axes[i] = look(AxisColors[i]).rgba();
		return GridOf(shown_, panel_.state, panel_.app.editor.grid, width(), height(), look.Px(16), colors);
	}

	void ViewCanvas::DrawGrid(QPainter& painter) const
	{
		const Projector projector(shown_, size());
		const bool flat = shown_.LooksFrom() && shown_.orthographic;
		for (const auto& each : Grid())
		{
			auto line = projector.Line(each.from, each.to);
			if (!line)
				continue;
			// on whole pixels
			if (flat)
				line = QLineF(std::round(line->x1()) + 0.5, std::round(line->y1()) + 0.5, std::round(line->x2()) + 0.5, std::round(line->y2()) + 0.5);
			painter.setPen(QPen(QColor::fromRgba(each.color), each.width));
			painter.drawLine(*line);
		}
	}

	void ViewCanvas::DrawObjects(QPainter& painter) const
	{
		const auto& look = Look::Get();
		const Projector projector(shown_, size());
		const auto forward = shown_.Forward(), from = shown_.Position();
		const auto boxes = BoxesIn(panel_.app.editor, shown_, panel_.state.shading, width(), height());
		const auto line = look(Color::ViewObject), selected = look(Color::ViewSelected);
		const QColor fill = look(Color::ViewSolid);
		QList<QLineF> marked;
		QList<QLineF> lines;
		// smooth lines take too long for thousands
		painter.setRenderHint(QPainter::Antialiasing, !shown_.LooksFrom() && boxes.size() <= 2000);
		for (const auto& box : boxes)
		{
			const bool solid = box.solid && std::ranges::all_of(box.corners, [&](const Vector3d& corner) { return projector.Depth(corner) > projector.Near(); });
			// only edges of faces that show
			bool shows[12] = {};
			for (const auto& face : BoxFaces)
			{
				const auto out = OutOf(box, face), at = (box.corners[face[0]] + box.corners[face[2]]) * 0.5;
				if (!solid || Dot(out, shown_.orthographic ? forward : at - from) >= 0.0)
					continue;
				for (int i = 0; i < 12; ++i)
					shows[i] = shows[i] || (std::ranges::find(face, BoxEdges[i][0]) != std::end(face) && std::ranges::find(face, BoxEdges[i][1]) != std::end(face));
				const float light = static_cast<float>(LightOn(out));
				QPointF points[4];
				for (int i = 0; i < 4; ++i)
					points[i] = projector.At(box.corners[face[i]]);
				painter.setPen(Qt::NoPen);
				painter.setBrush(QColor::fromRgbF(std::clamp(fill.redF() * light, 0.0f, 1.0f), std::clamp(fill.greenF() * light, 0.0f, 1.0f), std::clamp(fill.blueF() * light, 0.0f, 1.0f)));
				painter.drawPolygon(points, 4);
				painter.setBrush(Qt::NoBrush);
			}
			lines.clear();
			for (int i = 0; i < 12; ++i)
			{
				if (solid && !shows[i])
					continue;
				if (auto drawn = projector.Line(box.corners[BoxEdges[i][0]], box.corners[BoxEdges[i][1]]))
					lines.push_back(*drawn);
			}
			if (box.selected)
			{
				marked += lines;
				continue;
			}
			painter.setPen(QPen(box.trigger ? look(Color::ViewTrigger) : line, 1.0));
			painter.drawLines(lines);
		}
		painter.setPen(QPen(selected, 2.0, Qt::SolidLine, Qt::RoundCap));
		painter.drawLines(marked);
	}

	void ViewCanvas::AddTools(ViewShapes& shapes) const
	{
		const auto& editor = panel_.app.editor;
		const auto colors = MarkColorsOf(Look::Get());
		if (panel_.state.overlays)
			DrawCursor(editor, panel_.state, shapes);
		if (const auto* running = editor.Running())
			return running->Draw(editor, panel_.state, colors, shapes);
		for (const auto& handles : editor.handles)
		{
			if (panel_.state.overlays || handles->Always(editor))
				handles->Draw(editor, panel_.state, colors, shapes);
		}
	}

	ViewShapes ViewCanvas::Shapes()
	{
		const auto& look = Look::Get();
		const bool level = picture_->HasLevel();
		auto& editor = panel_.app.editor;
		const bool wires = panel_.state.shading == Shading::Wireframe;
		// their edges show through everything
		const bool lines = wires || (editor.xray && editor.mode == Mode::Object);
		const auto* meshes = panel_.app.Meshes(lines, &panel_.state, &shown_);
		ViewShapes shapes;
		if (meshes)
		{
			auto bit = [](MarkLayer layer) { return 1u << static_cast<unsigned>(layer); };
			const float pixel = static_cast<float>(look.Scale());
			const bool through = wires || editor.xray;
			shapes.meshes = !wires;
			if (lines)
				shapes.marks.push_back({bit(MarkLayer::Wire), pixel, 1.0f, true, 0.0f});
			// through things only faintly
			shapes.marks.push_back({bit(MarkLayer::Selected), 2.0f * pixel, wires ? 1.0f : 0.25f, true, 0.0f});
			shapes.marks.push_back({bit(MarkLayer::Selected), 2.0f * pixel, 1.0f, wires, 0.6f});
			shapes.marks.push_back({bit(MarkLayer::EditFaces), 1.0f, 1.0f, through, 0.3f});
			shapes.marks.push_back({bit(MarkLayer::EditEdges), 1.25f * pixel, 1.0f, through, 0.6f});
			shapes.marks.push_back({bit(MarkLayer::EditVertices), 6.0f * pixel, 1.0f, through, 0.9f});
		}
		auto drawn = [&](const Object& object) {
			return meshes && meshes->Has(object.id) && (!editor.IsSelected(object) || meshes->Outlined(object.id) || object.id == editor.Editing());
		};
		if (level)
			shapes.level = panel_.state.shading;
		shapes.plain = look(panel_.state.shading == Shading::Wireframe ? Color::ViewObject : Color::ViewSolid).rgba();
		shapes.back = look(Color::ViewBack).rgba();
		shapes.lines = Grid();
		const auto line = look(Color::ViewObject).rgba(), selected = look(Color::ViewSelected).rgba(), trigger = look(Color::ViewTrigger).rgba();
		const QColor fill = look(Color::ViewSolid);
		for (const auto& box : BoxesIn(editor, shown_, panel_.state.shading, width(), height(), level, drawn))
		{
			auto& to = box.selected ? shapes.over : shapes.lines;
			for (const auto& edge : BoxEdges)
				to.push_back({box.corners[edge[0]], box.corners[edge[1]], box.selected ? selected : box.trigger ? trigger : line, box.selected ? 2.0f : 1.0f});
			if (!box.solid)
				continue;
			for (const auto& face : BoxFaces)
			{
				const float light = static_cast<float>(LightOn(OutOf(box, face)));
				const auto color = QColor::fromRgbF(std::clamp(fill.redF() * light, 0.0f, 1.0f), std::clamp(fill.greenF() * light, 0.0f, 1.0f), std::clamp(fill.blueF() * light, 0.0f, 1.0f)).rgba();
				for (const auto& [a, b, c] : {std::array{0, 1, 2}, std::array{0, 2, 3}})
					shapes.triangles.push_back({{box.corners[face[a]], box.corners[face[b]], box.corners[face[c]]}, color});
			}
		}
		AddTools(shapes);
		return shapes;
	}

	QPointF ViewCanvas::AxesMiddle() const
	{
		const auto& look = Look::Get();
		return QPointF(width() - inset_ - look.Px(10 + 46), look.Px(44 + 46));
	}

	bool ViewCanvas::HasAxes() const
	{
		return panel_.state.overlays && width() - inset_ >= Look::Get().Px(200) && height() >= Look::Get().Px(150);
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
		const auto last = ToolAt(2);
		return HasAxes() && !short_ && last.bottom() + Look::Get().Px(10) <= height() ? 3 : 0;
	}

	QRect ViewCanvas::ToolAt(int i) const
	{
		const auto& look = Look::Get();
		return {width() - inset_ - look.Px(10 + 30), look.Px(44 + 92 + 6 + i * 34), look.Px(30), look.Px(30)};
	}

	void ViewCanvas::DrawOverlay(QPainter& painter, const ViewShapes& shapes) const
	{
		const auto& look = Look::Get();
		const auto& state = panel_.state;
		const QPointF middle_(width() / 2.0, height() / 2.0);
		painter.setRenderHint(QPainter::Antialiasing);
		for (const auto& line : shapes.flat)
		{
			QPolygonF points;
			for (const auto& point : line.points)
				points.push_back(middle_ + QPointF(point.x, point.y));
			painter.setPen(line.color ? QPen(QColor::fromRgba(line.color), line.width, line.dashed ? Qt::DashLine : Qt::SolidLine) : QPen(Qt::NoPen));
			painter.setBrush(line.fill ? QBrush(QColor::fromRgba(line.fill)) : QBrush(Qt::NoBrush));
			line.closed ? painter.drawPolygon(points) : painter.drawPolyline(points);
		}
		painter.setBrush(Qt::NoBrush);
		for (const auto& each : shapes.texts)
		{
			const auto text = Q(each.text);
			if (each.boxed)
			{
				const int wide = look.TextWidth(text) + look.Px(12), tall = look.Px(19);
				const QRect box(static_cast<int>(middle_.x() + each.x) - wide / 2, static_cast<int>(middle_.y() + each.y) - tall / 2, wide, tall);
				painter.fillRect(box, QColor(38, 38, 38, 235));
				look.Text(painter, box, text, look(Color::ViewText), Qt::AlignHCenter);
				continue;
			}
			const QRect line(static_cast<int>(middle_.x() + each.x), static_cast<int>(middle_.y() + each.y), look.Px(200), look.Px(19));
			for (const auto& by : {QPoint(1, 1), QPoint(0, 1), QPoint(-1, 0), QPoint(1, 0), QPoint(0, 2)})
				look.Text(painter, line.translated(by), text, QColor(0, 0, 0, 170));
			look.Text(painter, line, text, look(Color::ViewText));
		}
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
			const int left = look.Px(12), ball = HasAxes() ? look.Px(110) : left;
			int y = look.Px(46);
			for (const auto& text : lines)
			{
				const QRect line(left, y, std::max(0, width() - inset_ - left - ball), look.Px(19));
				auto shadow = QColor(0, 0, 0, 170);
				for (const auto& by : {QPoint(1, 1), QPoint(0, 1), QPoint(-1, 0), QPoint(1, 0), QPoint(0, 2)})
					look.Text(painter, line.translated(by), text, shadow);
				look.Text(painter, line, text, look(Color::ViewText));
				y += look.Px(19);
			}
		}
		if (!HasAxes())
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

	bool ViewCanvas::Render(QImage* to)
	{
		const auto shapes = Shapes();
		const double scale = devicePixelRatioF();
		const QSize pixels(static_cast<int>(width() * scale), static_cast<int>(height() * scale));
		QImage overlay(pixels, QImage::Format_ARGB32_Premultiplied);
		overlay.setDevicePixelRatio(scale);
		overlay.fill(Qt::transparent);
		{
			QPainter painter(&overlay);
			DrawOverlay(painter, shapes);
		}
		if (overlay != overlay_)
		{
			overlay_ = std::move(overlay);
			++version_;
		}
		ViewFrame frame;
		frame.window = reinterpret_cast<void*>(winId());
		frame.width = pixels.width();
		frame.height = pixels.height();
		frame.camera = shown_;
		frame.shapes = &shapes;
		frame.overlay = reinterpret_cast<const ShapeColor*>(overlay_.constBits());
		frame.overlayVersion = version_;
		if (to)
		{
			*to = QImage(pixels, QImage::Format_RGB32);
			frame.picture = reinterpret_cast<ShapeColor*>(to->bits());
		}
		return picture_->Draw(frame);
	}

	QImage ViewCanvas::Picture()
	{
		if (!picture_)
			return grab().toImage();
		QImage picture;
		Render(&picture);
		return picture;
	}

	void ViewCanvas::paintEvent(QPaintEvent*)
	{
		if (picture_)
		{
			// more of the level comes in for a while
			if (Render() || still_.elapsed() < 3000)
				update();
			return;
		}
		panel_.app.Meshes(false);
		ViewShapes shapes;
		AddTools(shapes);
		QPainter painter(this);
		painter.fillRect(rect(), Look::Get()(Color::ViewBack));
		const bool gridFirst = !shown_.orthographic || !shown_.LooksFrom();
		if (gridFirst)
			DrawGrid(painter);
		DrawObjects(painter);
		if (!gridFirst)
			DrawGrid(painter);
		const Projector projector(shown_, size());
		for (const auto& each : shapes.over)
		{
			painter.setPen(QPen(QColor::fromRgba(each.color), each.width));
			if (const auto line = projector.Line(each.from, each.to))
				painter.drawLine(*line);
		}
		DrawOverlay(painter, shapes);
	}

	void ViewCanvas::Start(Drag drag, Qt::MouseButton button)
	{
		drag_ = drag;
		zoomed_ = 0.0;
		MouseDrag::Begin(*this, button, [this, was = panel_.state.camera] {
			if (std::exchange(drag_, Drag::None) == Drag::Click)
				return;
			panel_.state.camera = was;
			Changed();
		});
		const auto& editor = panel_.app.editor;
		const auto at = FromMiddle(pressed_);
		if (drag == Drag::Turn || drag == Drag::Axes)
			ReachMiddle(editor, panel_.state);
		else if (drag == Drag::Pan || drag == Drag::Zoom)
			ReachAt(editor, panel_.state, at.x(), at.y(), drag == Drag::Pan ? Reaching::Pan : Reaching::Zoom);
		dragFrom_ = dragged_ = panel_.state.camera;
	}

	void ViewCanvas::StartFlying()
	{
		if (fly_)
			return;
		drag_ = Drag::None;
		HideTip();
		over_ = -1;
		fly_.emplace(panel_.state.camera);
		panel_.state.camera = fly_->Now();
		Changed();
		last_ = QCursor::pos();
		setProperty("takesKeys", true);
		setFocus();
		setCursor(Qt::BlankCursor);
		grabMouse();
	}

	void ViewCanvas::EndFlying(bool keep)
	{
		if (!fly_)
			return;
		flying_->stop();
		panel_.state.camera = keep ? fly_->Now() : fly_->Before();
		fly_.reset();
		setProperty("takesKeys", false);
		releaseMouse();
		unsetCursor();
		Changed();
	}

	bool ViewCanvas::HoldKey(const QKeyEvent& event, bool held)
	{
		constexpr std::pair<int, Fly::Way> ways[] = {{Qt::Key_W, Fly::Forward}, {Qt::Key_S, Fly::Back}, {Qt::Key_A, Fly::Left}, {Qt::Key_D, Fly::Right}, {Qt::Key_E, Fly::Up}, {Qt::Key_Q, Fly::Down},
			{Qt::Key_Up, Fly::Forward}, {Qt::Key_Down, Fly::Back}, {Qt::Key_Left, Fly::Left}, {Qt::Key_Right, Fly::Right}};
		const auto way = std::ranges::find(ways, event.key(), &std::pair<int, Fly::Way>::first);
		if (way == std::end(ways))
			return false;
		if (event.isAutoRepeat())
			return true;
		// up to now with the keys as they were
		FlyOn();
		fly_->Hold(way->second, held);
		if (!fly_->Moving())
			flying_->stop();
		else if (!flying_->isActive())
		{
			flown_.start();
			flying_->start();
		}
		return true;
	}

	void ViewCanvas::FlyOn()
	{
		if (!fly_ || !flying_->isActive())
			return;
		const double seconds = static_cast<double>(flown_.nsecsElapsed()) / 1.0e9;
		flown_.restart();
		const auto from = fly_->Now();
		fly_->Move(seconds, panel_.app.editor.speed, QGuiApplication::keyboardModifiers() & Qt::ShiftModifier);
		fly_->Lift(LiftOut(panel_.app.editor, from, fly_->Now()));
		panel_.state.camera = fly_->Now();
		Changed();
	}

	void ViewCanvas::keyPressEvent(QKeyEvent* event)
	{
		if (fly_)
		{
			if (event->key() == Qt::Key_Escape)
				EndFlying(false);
			else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
				EndFlying(true);
			else
				HoldKey(*event, true);
			return;
		}
		QWidget::keyPressEvent(event);
	}

	void ViewCanvas::keyReleaseEvent(QKeyEvent* event)
	{
		if (!fly_ || !HoldKey(*event, false))
			QWidget::keyReleaseEvent(event);
	}

	void ViewCanvas::focusOutEvent(QFocusEvent* event)
	{
		EndFlying(true);
		QWidget::focusOutEvent(event);
	}

	void ViewCanvas::mousePressEvent(QMouseEvent* event)
	{
		if (fly_)
		{
			if (event->button() == Qt::LeftButton || event->button() == Qt::RightButton)
				EndFlying(event->button() == Qt::LeftButton);
			return;
		}
		if (panel_.app.editor.Running())
		{
			if (Runs() && Give(OperationInput::Kind::Press, At(*event), event->button()))
			{
				menu_ = false;
				return;
			}
			if (event->button() != Qt::MiddleButton)
				return;
		}
		panel_.app.SetCurrent(&panel_);
		setFocus(Qt::MouseFocusReason);
		const auto at = event->position();
		last_ = event->globalPosition();
		pressed_ = at;
		twice_ = false;
		moved_ = false;
		menu_ = event->button() == Qt::RightButton;
		center_ = event->button() == Qt::MiddleButton && event->modifiers() & Qt::AltModifier;
		if (event->button() == Qt::MiddleButton)
			Start(event->modifiers() & Qt::ShiftModifier ? Drag::Pan : event->modifiers() & Qt::ControlModifier ? Drag::Zoom : Drag::Turn, event->button());
		else if (event->button() == Qt::LeftButton)
		{
			if (over_ == 12)
				panel_.app.Run("view.perspective");
			else if (Grab(At(*event)))
				return;
			else if (over_ >= 10)
				Start(over_ == 10 ? Drag::Zoom : Drag::Pan, event->button());
			else
				Start(HasAxes() && QLineF(at, AxesMiddle()).length() < Look::Get().Px(46) ? Drag::Axes : Drag::Click, event->button());
		}
	}

	void ViewCanvas::mouseDoubleClickEvent(QMouseEvent* event)
	{
		mousePressEvent(event);
		twice_ = event->button() == Qt::LeftButton;
	}

	bool ViewCanvas::Grab(const Pointer& at)
	{
		auto& editor = panel_.app.editor;
		if (over_ >= 0 || (HasAxes() && std::hypot(at.x + width() / 2.0 - AxesMiddle().x(), at.y + height() / 2.0 - AxesMiddle().y()) < Look::Get().Px(46)))
			return false;
		editor.pointer = at;
		for (auto handles = editor.handles.rbegin(); handles != editor.handles.rend(); ++handles)
		{
			if (!panel_.state.overlays && !(*handles)->Always(editor))
				continue;
			if (auto operation = (*handles)->Grab(editor, at))
			{
				editor.Start(std::move(operation), true);
				FollowRunning();
				return true;
			}
		}
		return false;
	}

	void ViewCanvas::mouseMoveEvent(QMouseEvent* event)
	{
		const auto at = event->position();
		if (fly_)
		{
			const auto global = event->globalPosition();
			const auto by = global - last_;
			last_ = global;
			if (by.isNull())
				return;
			fly_->Look(by.x(), by.y());
			panel_.state.camera = fly_->Now();
			Changed();
			const auto middle = mapToGlobal(rect().center());
			if ((global - middle).manhattanLength() > 100.0 && MoveMouse(*event, middle))
				last_ = middle;
			return;
		}
		if (panel_.app.editor.Running() && drag_ == Drag::None)
		{
			if (!Runs())
				return;
			Give(OperationInput::Kind::Move, At(*event));
			if (running_ && panel_.app.editor.Running()->Wraps() && !rect().contains(at.toPoint()))
			{
				const QPoint to(((static_cast<int>(at.x()) % width()) + width()) % width(), ((static_cast<int>(at.y()) % height()) + height()) % height());
				if (MoveMouse(*event, mapToGlobal(to)))
					wrapped_ += at - QPointF(to);
			}
			return;
		}
		panel_.app.SetCurrent(&panel_);
		auto& editor = panel_.app.editor;
		editor.pointer = At(*event);
		if (event->buttons() == Qt::NoButton)
		{
			bool hot = false;
			for (const auto& handles : editor.handles)
				hot = handles->Hover(editor, editor.pointer) || hot;
			if (hot || std::exchange(hot_, hot))
				update();
			hot_ = hot;
			int over = -1;
			if (HasAxes())
			{
				for (const auto& ball : Balls())
				{
					if (QLineF(at, ball.at).length() <= Look::Get().Px(10))
						over = ball.axis * 2 + !ball.front;
				}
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
					ShowTip({mapToGlobal(place.topLeft()), place.size()}, names[over - 10], over == 12 ? KeyTextOf(panel_.app, "view.perspective") : QString(), TipPlace::Beside);
				}
				else
					HideTip();
			}
			return;
		}
		moved_ = moved_ || QLineF(at, pressed_).length() >= 4.0;
		if (drag_ == Drag::Click)
		{
			const auto tool = editor.toolDrags.find(editor.tool);
			if (tool == editor.toolDrags.end() || QLineF(at, pressed_).length() < 4.0)
				return;
			editor.pointer = At(pressed_, event->modifiers());
			if (auto operation = tool->second(editor.pointer))
			{
				drag_ = Drag::None;
				MouseDrag::End();
				editor.Start(std::move(operation), true);
				FollowRunning();
				if (Runs())
					Give(OperationInput::Kind::Move, At(*event));
			}
			return;
		}
		if (menu_ && drag_ == Drag::None && editor.rightDrag && event->modifiers() & Qt::ControlModifier && QLineF(at, pressed_).length() >= 4.0)
		{
			editor.pointer = At(pressed_, event->modifiers());
			if (auto operation = editor.rightDrag(editor.pointer))
			{
				menu_ = false;
				editor.Start(std::move(operation), true);
				FollowRunning();
				if (Runs())
					Give(OperationInput::Kind::Move, At(*event));
			}
			return;
		}
		if (drag_ == Drag::None)
			return;
		const auto global = event->globalPosition();
		const auto by = global - last_;
		if (drag_ == Drag::Axes && QLineF(at, pressed_).length() < 4.0 && by.manhattanLength() < 4.0)
			return;
		last_ = global;
		auto& camera = dragged_;
		if (drag_ == Drag::Pan)
			camera.Pan(by.x(), by.y(), height());
		else if (drag_ == Drag::Zoom)
		{
			zoomed_ += by.y();
			const auto from = FromMiddle(pressed_);
			camera = dragFrom_;
			camera.Zoom(std::pow(1.01, zoomed_), from.x(), from.y(), height());
		}
		else
		{
			drag_ = Drag::Turn;
			camera.Turn(by.x(), by.y());
		}
		panel_.state.camera = camera;
		panel_.state.camera.target.z += LiftOut(editor, dragFrom_, camera);
		Changed();
		// a real mouse comes back in at the other side
		if (!rect().contains(at.toPoint()))
		{
			const QPoint to(((static_cast<int>(at.x()) % width()) + width()) % width(), ((static_cast<int>(at.y()) % height()) + height()) % height());
			if (MoveMouse(*event, mapToGlobal(to)))
				last_ = mapToGlobal(QPointF(to));
		}
	}

	void ViewCanvas::mouseReleaseEvent(QMouseEvent* event)
	{
		auto& editor = panel_.app.editor;
		if (editor.Running() && drag_ == Drag::None)
		{
			if (Runs())
				Give(OperationInput::Kind::Release, At(*event), event->button());
			pressure_ = 1.0;
			return;
		}
		const auto from = FromMiddle(event->position());
		if (event->button() == Qt::RightButton && std::exchange(menu_, false) && drag_ == Drag::None)
		{
			editor.pointer = At(*event);
			if (!moved_ && std::ranges::any_of(editor.rightClicks, [&](const auto& click) { return click(editor.pointer); }))
				return FollowRunning();
			editor.ClickForMenu(panel_.state, shown_, from.x(), from.y());
			QMenu menu(this);
			FillMenu(menu, panel_.app, ObjectMenu(editor.mode, SculptedGround(editor) != nullptr));
			menu.exec(event->globalPosition().toPoint());
			return;
		}
		const auto drag = std::exchange(drag_, Drag::None);
		if (event->button() == Qt::MiddleButton && std::exchange(center_, false) && !moved_)
		{
			CenterAt(editor, panel_.state, from.x(), from.y());
			panel_.state.smooth = true;
			return editor.Tell(Editor::What::View);
		}
		if (event->button() != Qt::LeftButton)
			return;
		const auto clicked = editor.toolClicks.find(editor.tool);
		if (drag == Drag::Click && QLineF(event->position(), pressed_).length() < 4.0 && (clicked == editor.toolClicks.end() || !clicked->second(At(*event))))
		{
			editor.pointer = At(*event);
			editor.pointer.twice = std::exchange(twice_, false);
			editor.click(editor.pointer, shown_);
			editor.pointer.twice = false;
		}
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
		// Alt turns it sideways
		const auto delta = event->angleDelta();
		double notches = (delta.y() != 0 ? delta.y() : delta.x()) / 120.0;
		if (notches == 0.0)
			return;
		auto& editor = panel_.app.editor;
		if (fly_)
		{
			FlyOn();
			return editor.SetSpeed(editor.speed * std::pow(1.2, notches));
		}
		if (editor.Running() && (!Runs() || Give(OperationInput::Kind::Wheel, At(event->position() + wrapped_, event->modifiers()), Qt::NoButton, notches)))
			return;
		panel_.app.SetCurrent(&panel_);
		auto& view = panel_.state;
		const auto at = FromMiddle(event->position());
		if (event->modifiers() & Qt::AltModifier)
			CutThrough(editor, view, notches > 0.0 ? std::max(1, static_cast<int>(notches)) : std::min(-1, static_cast<int>(notches)));
		else if (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))
		{
			ReachAt(editor, view, at.x(), at.y());
			const auto was = view.camera;
			// up goes right or up
			const bool sideways = event->modifiers() & Qt::ControlModifier;
			view.camera.Pan(sideways ? -notches * 40.0 : 0.0, sideways ? 0.0 : notches * 40.0, height());
			view.camera.target.z += LiftOut(editor, was, view.camera);
		}
		else
		{
			if (panel_.app.store.Is("invert_zoom", false))
				notches = -notches;
			const bool toMouse = panel_.app.store.Is("zoom_to_mouse", true);
			const auto was = view.camera;
			ZoomAt(editor, view, std::pow(1.2, -notches), toMouse ? at.x() : 0.0, toMouse ? at.y() : 0.0);
			view.camera.target.z += LiftOut(editor, was, view.camera);
		}
		Changed();
	}

	void ViewCanvas::tabletEvent(QTabletEvent* event)
	{
		// the mouse event that comes with it does the rest
		if (event->type() != QEvent::TabletRelease)
			pressure_ = event->type() == QEvent::TabletPress || event->buttons() != Qt::NoButton ? event->pressure() : 1.0;
		event->ignore();
	}

	void ViewCanvas::leaveEvent(QEvent*)
	{
		HideTip();
		for (const auto& handles : panel_.app.editor.handles)
			handles->Leave();
		if (std::exchange(hot_, false))
			update();
		if (over_ != -1)
		{
			over_ = -1;
			update();
		}
	}

	/// A view's menus and buttons. What there's no room for is in the menus
	class ViewPanel::Header : public QWidget
	{
	public:
		Header(ViewPanel& panel, Button* kind) : QWidget(&panel), panel_(panel), kind_(kind), status_(new Status(this, panel))
		{
			status_->hide();
			kind_->setParent(this);
			Make();
		}

		void Update()
		{
			const auto& editor = panel_.app.editor;
			const auto status = editor.Running() && editor.RunningIn() == &panel_.state ? Q(editor.Running()->Status(editor)) : QString();
			status_->setGeometry(rect());
			status_->setVisible(!status.isEmpty());
			status_->raise();
			if (status_->text != status)
			{
				status_->text = status;
				status_->update();
			}
			if (mode_ != panel_.app.editor.mode)
				return Make();
			ShowState();
			if (brush_ && SculptedGround(panel_.app.editor) && FieldsOf(brushShown_) != FieldsOf(panel_.app.editor.tool))
				return Make();
			if (brush_ && brushShown_ != panel_.app.editor.tool)
				Place();
			if (material_)
				material_->SetText(MaterialName());
			for (const auto& [field, make] : fields_)
				field->Set(make(panel_.app.editor));
			if (placed_ != panel_.app.editor.orientation)
				Place();
		}

	protected:
		void ShowState()
		{
			for (const auto& [button, command] : commands_)
				button->SetOn(IsOn(command));
			shadings_->SetIcon(Q(panel_.app.editor.commands.Find(Shadings[static_cast<std::size_t>(panel_.state.shading)])->icon));
		}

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

		static constexpr const char* Shadings[] = {"view.wireframe", "view.solid", "view.textured", "view.lit"};

		void Overlays(QMenu& menu)
		{
			panel_.app.SetCurrent(&panel_);
			FillMenu(menu, panel_.app, {{"view.overlays", {}, {}}, {}, {"view.grid", {}, {}}, {"view.axes", {}, {}}, {"view.text", {}, {}}});
			StayOpen(menu);
		}

		void ShadingMenu(QMenu& menu)
		{
			panel_.app.SetCurrent(&panel_);
			Menu items;
			for (const auto* command : Shadings)
				items.push_back({command, {}, {}});
			FillMenu(menu, panel_.app, items);
		}

		void Orientations(QMenu& menu) { Choices(menu, {"Global", "Local", "Normal", "View"}, panel_.app.editor.orientation); }
		void Pivots(QMenu& menu)
		{
			Choices(menu, {"Bounding Box Center", "3D Cursor", "Individual Origins", "Median Point", "Active Element"}, panel_.app.editor.pivot);
		}

		/// The View menu's end, with the buttons that aren't shown
		void AddHidden(QMenu& menu)
		{
			menu.addSeparator();
			if (shading_.front()->isHidden() && shadings_->isHidden())
				ShadingMenu(*menu.addMenu("Viewport Shading"));
			if (overlays_->isHidden())
				Overlays(*menu.addMenu("Viewport Overlays"));
			if (brush_)
				return;
			if (orientation_->isHidden())
				Orientations(*menu.addMenu("Transform Orientations"));
			if (pivot_->isHidden())
				Pivots(*menu.addMenu("Pivot Point"));
		}

		Button* AddCommand(QWidget* parent, const std::string& command)
		{
			auto* button = CommandButton(parent, panel_.app, command, false);
			// "Mirror X" is an X
			if (const auto* found = panel_.app.editor.commands.Find(command); found->icon.empty())
				button->SetText(Q(found->text).right(1));
			button->clicked = [this, command] {
				panel_.app.SetCurrent(&panel_);
				// some do more with a key held
				const auto held = QGuiApplication::keyboardModifiers();
				const auto other = command + (held & Qt::ShiftModifier ? "_extend" : held & Qt::ControlModifier ? "_expand" : "");
				panel_.app.Run(panel_.app.editor.commands.Find(other) ? other : command);
			};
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
			fields_.clear();
			brush_ = material_ = nullptr;
			auto& editor = panel_.app.editor;
			mode_ = editor.mode;
			const bool edit = mode_ == Mode::Edit;
			left_.push_back(kind_);
			auto* mode = modeButton_ = Add(left_, new Button(this, edit ? "mesh" : mode_ == Mode::Sculpt ? "sculpt" : "object", ModeName(), true));
			mode->menu = [this](QMenu& menu) { FillMenu(menu, panel_.app, ModeMenu()); };
			SetTip(*mode, "Mode", [&app = panel_.app] { return KeyTextOf(app, "mode.menu"); });
			if (edit)
				left_.push_back(Joined({"mesh.vertices", "mesh.edges", "mesh.faces"}));
			for (const auto& item : ViewMenus(mode_, SculptedGround(panel_.app.editor) != nullptr))
			{
				auto* button = Add(menus_, new Button(this, {}, Q(item.text), false, Button::Style::Menu));
				button->menu = [this, items = item.items, isView = item.text == "View"](QMenu& menu) {
					panel_.app.SetCurrent(&panel_);
					FillMenu(menu, panel_.app, items);
					if (isView)
						AddHidden(menu);
				};
			}
			hamburger_ = new Button(this, "menu");
			hamburger_->menu = [this](QMenu& menu) {
				panel_.app.SetCurrent(&panel_);
				FillMenu(menu, panel_.app, ViewMenus(mode_, SculptedGround(panel_.app.editor) != nullptr));
				AddHidden(*menu.actions().front()->menu());
			};
			menus_.push_back(hamburger_);

			orientation_ = Add(middle_, new Button(this, "global_axes", Q(editor.orientation), true));
			SetTip(*orientation_, "Transform Orientations");
			orientation_->menu = [this](QMenu& menu) { Orientations(menu); };
			pivot_ = Add(middle_, new Button(this, "pivot", {}, true));
			SetTip(*pivot_, "Pivot Point");
			pivot_->menu = [this](QMenu& menu) { Pivots(menu); };
			if (mode_ == Mode::Sculpt)
				MakeBrush();

			walk_ = Add(right_, AddCommand(this, "view.walk"));
			overlays_ = Add(right_, new Button(this, "overlays", {}, true));
			SetTip(*overlays_, "Viewport Overlays");
			overlays_->menu = [this](QMenu& menu) { Overlays(menu); };
			if (edit)
				Add(right_, AddCommand(this, "mesh.xray"));
			shading_.push_back(Joined({std::begin(Shadings), std::end(Shadings)}));
			shadings_ = Add(shading_, new Button(this, "lit", {}, true));
			SetTip(*shadings_, "Viewport Shading");
			shadings_->menu = [this](QMenu& menu) { ShadingMenu(menu); };
			ShowState();
			Place();
		}

		QString ModeName() const { return mode_ == Mode::Edit ? "Edit Mode" : mode_ == Mode::Sculpt ? "Sculpt Mode" : "Object Mode"; }

		/// Sculpt Mode's, in place of what moving things goes by
		void MakeBrush()
		{
			for (auto* widget : middle_)
			{
				widget->hide();
				widget->deleteLater();
			}
			middle_.clear();
			auto& editor = panel_.app.editor;
			const bool terrain = SculptedGround(editor) != nullptr;
			brush_ = Add(middle_, new Button(this, "sculpt", " ", true));
			SetTip(*brush_, "Brush");
			brush_->menu = [this, terrain](QMenu& menu) {
				Menu items;
				for (const auto& group : gmx::editor::Tools(Mode::Sculpt, terrain))
				{
					for (const auto& tool : group)
						items.push_back({tool, {}, {}});
				}
				FillMenu(menu, panel_.app, items);
			};
			if (terrain && editor.tool == "tool.ground_paint")
			{
				material_ = Add(middle_, new Button(this, "material", MaterialName(), true));
				SetTip(*material_, "Material");
				material_->menu = [this](QMenu& menu) { Materials(menu); };
			}
			using Make_ = Property (*)(Editor&);
			for (const auto& [make, command] : {std::pair<Make_, const char*>(terrain ? &GroundRadius : &SculptRadius, terrain ? "ground.radius" : "sculpt.radius"),
					 std::pair<Make_, const char*>(terrain ? &GroundStrength : &SculptStrength, terrain ? "ground.strength" : "sculpt.strength")})
			{
				if (editor.tool == "tool.ground_holes" && make == &GroundStrength)
					continue;
				auto* field = new HeaderNumber(this, make(editor));
				field->show();
				SetTip(*field, Q(editor.commands.Find(command)->text), [&app = panel_.app, command] { return KeyTextOf(app, command); });
				middle_.push_back(field);
				fields_.emplace_back(field, make);
			}
			if (terrain)
				return;
			middle_.push_back(Joined({"sculpt.add", "sculpt.subtract"}));
			right_.push_back(new MirrorIcon(this));
			right_.back()->show();
			right_.push_back(Joined({"sculpt.mirror_x", "sculpt.mirror_y", "sculpt.mirror_z"}));
		}

		/// A different number for a heightmap's brush with other fields
		static int FieldsOf(const std::string& tool) { return tool == "tool.ground_paint" ? 1 : tool == "tool.ground_holes" ? 2 : 0; }

		/// What the brush paints
		QString MaterialName() const
		{
			const auto ground = SculptedGround(panel_.app.editor);
			const auto materials = ground ? GroundMaterials(*ground) : std::vector<std::string>();
			const auto slot = static_cast<std::size_t>(std::max(panel_.app.editor.ground.slot, 0));
			return slot < materials.size() ? Q(materials[slot]).section('/', -1) : QString();
		}

		void Materials(QMenu& menu)
		{
			auto& editor = panel_.app.editor;
			const auto ground = SculptedGround(editor);
			const auto materials = ground ? GroundMaterials(*ground) : std::vector<std::string>();
			for (int slot = 0; slot < static_cast<int>(materials.size()); ++slot)
			{
				auto* action = AddCheck(menu, Q(materials[static_cast<std::size_t>(slot)]).section('/', -1), slot == editor.ground.slot);
				QObject::connect(action, &QAction::triggered, this, [&editor, slot] {
					editor.ground.slot = slot;
					editor.Tell(Editor::What::Tools);
				});
			}
		}

		void Choices(QMenu& menu, const QStringList& names, std::string& now)
		{
			for (const auto& name : names)
			{
				auto* action = AddCheck(menu, name, name.toStdString() == now);
				QObject::connect(action, &QAction::triggered, this, [this, name, &now] {
					now = name.toStdString();
					panel_.app.editor.Tell(Editor::What::Tools);
				});
			}
		}

		/// Each step gives up a little more until it all fits
		void Place()
		{
			const auto& look = Look::Get();
			const int gap = look.Px(6), tall = look.Px(24), top = (height() - tall) / 2;
			const auto& editor = panel_.app.editor;
			const std::vector<QWidget*> names(menus_.begin(), menus_.end() - 1);
			const auto show = [](const std::vector<QWidget*>& widgets, bool shown) {
				for (auto* widget : widgets)
					widget->setVisible(shown);
			};
			for (const auto* part : std::initializer_list<const std::vector<QWidget*>*>{&left_, &names, &middle_, &right_})
				show(*part, true);
			modeButton_->SetText(ModeName());
			placed_ = editor.orientation;
			if (brush_)
			{
				const auto* tool = editor.commands.Find(brushShown_ = editor.tool);
				brush_->SetIcon(Q(tool->icon));
				brush_->SetText(Q(tool->text));
			}
			else
				orientation_->SetText(Q(placed_));
			shading_.front()->show();
			shadings_->hide();
			hamburger_->hide();

			const auto widthOf = [&](const std::vector<QWidget*>& widgets, int after) {
				int width = 0;
				for (const auto* widget : widgets)
					width += widget->isHidden() ? 0 : widget->sizeHint().width() + after;
				return width;
			};
			const auto namesWidth = [&] { return names.front()->isHidden() ? 0 : widthOf(names, 0) + gap; };
			const auto needed = [&] { return gap + widthOf(left_, gap) + namesWidth() + widthOf({hamburger_}, gap) + widthOf(middle_, gap) + widthOf(right_, gap) + widthOf(shading_, gap); };
			// what gives way first, and how it comes back
			struct Step
			{
				std::function<void()> give;
				std::function<void()> back;
			};
			std::vector<Step> steps;
			if (brush_)
				steps.push_back({[&] { brush_->SetText({}); }, [&] { brush_->SetText(Q(editor.commands.Find(brushShown_)->text)); }});
			else
				steps.push_back({[&] { orientation_->SetText({}); }, [&] { orientation_->SetText(Q(placed_)); }});
			// the last one goes first
			for (auto widget = middle_.rbegin(); widget != middle_.rend(); ++widget)
				steps.push_back({[widget = *widget] { widget->hide(); }, [widget = *widget] { widget->show(); }});
			steps.push_back({[&] { walk_->hide(); }, [&] { walk_->show(); }});
			steps.push_back({[&] { modeButton_->SetText({}); }, [&] { modeButton_->SetText(ModeName()); }});
			steps.push_back({[&] { show(names, false); hamburger_->show(); }, [&] { show(names, true); hamburger_->hide(); }});
			steps.push_back({[&] { shading_.front()->hide(); shadings_->show(); }, [&] { shading_.front()->show(); shadings_->hide(); }});
			steps.push_back({[&] { show(right_, false); }, [&] { show(right_, true); walk_->hide(); }});
			steps.push_back({[&] { show(std::vector<QWidget*>(left_.begin() + 2, left_.end()), false); }, [&] { show(std::vector<QWidget*>(left_.begin() + 2, left_.end()), true); }});
			steps.push_back({[&] { shadings_->hide(); }, [&] { shadings_->show(); }});
			steps.push_back({[&] { modeButton_->hide(); }, [&] { modeButton_->show(); }});
			steps.push_back({[&] { hamburger_->hide(); }, [&] { hamburger_->show(); }});
			std::size_t given = 0;
			while (given < steps.size() && needed() > width())
				steps[given++].give();
			// a wide one that went may leave room for those before it
			for (std::size_t i = given; i-- > 0 && given < 9;)
			{
				if (i + 1 == given)
					continue;
				steps[i].back();
				if (needed() > width())
					steps[i].give();
			}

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
			const int rightStart = std::max(leftEnd, width() - widthOf(right_, gap) - widthOf(shading_, gap));
			x = rightStart;
			for (const auto* part : {&right_, &shading_})
			{
				for (auto* widget : *part)
					put(widget, gap);
			}
			x = leftEnd + (rightStart - leftEnd - widthOf(middle_, gap)) / 2;
			for (auto* widget : middle_)
				put(widget, gap);
		}

		void resizeEvent(QResizeEvent*) override { Place(); }
		void paintEvent(QPaintEvent*) override { QPainter(this).fillRect(rect(), Over(panel_.app, Color::ViewHeader)); }
		// not through to the view
		void mousePressEvent(QMouseEvent*) override {}
		void contextMenuEvent(QContextMenuEvent* event) override
		{
			panel_.OpenAreaMenu(event->globalPos());
		}

	private:
		/// A number with room for its name
		class HeaderNumber : public NumberField
		{
		public:
			using NumberField::NumberField;
			QSize sizeHint() const override { return {Look::Get().Px(136), Look::Get().Px(24)}; }
		};

		/// Before the axes it's about
		class MirrorIcon : public QWidget
		{
		public:
			using QWidget::QWidget;
			QSize sizeHint() const override { return {Look::Get().Px(18), Look::Get().Px(24)}; }

		protected:
			void paintEvent(QPaintEvent*) override
			{
				QPainter painter(this);
				const auto& look = Look::Get();
				const int size = look.Px(16);
				look.Icon(painter, "mirror", QRect((width() - size) / 2, (height() - size) / 2, size, size), look(Color::Text));
			}
		};

		/// An operation's numbers over the menus
		class Status : public QWidget
		{
		public:
			Status(QWidget* parent, const ViewPanel& panel) : QWidget(parent), panel_(panel) {}
			QString text;

		protected:
			void paintEvent(QPaintEvent*) override
			{
				QPainter painter(this);
				const auto& look = Look::Get();
				painter.fillRect(rect(), Over(panel_.app, Color::ViewHeader));
				look.Text(painter, rect().adjusted(look.Px(12), 0, -look.Px(12), 0), text, look(Color::Text));
			}

		private:
			const ViewPanel& panel_;
		};

		ViewPanel& panel_;
		Button* kind_;
		Status* status_;
		Button* modeButton_ = nullptr;
		Button* orientation_ = nullptr;
		/// The orientation there was room made for
		std::string placed_;
		Button* pivot_ = nullptr;
		/// Null outside Sculpt Mode, and the two before it are gone in it
		Button* brush_ = nullptr;
		/// Null but for painting ground
		Button* material_ = nullptr;
		std::string brushShown_;
		std::vector<std::pair<Field*, Property (*)(Editor&)>> fields_;
		Button* walk_ = nullptr;
		Button* overlays_ = nullptr;
		/// All four in one
		Button* shadings_ = nullptr;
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
			view_->wholeLabels = true;
			view_->resized = [this] { Place(); };
			layout->addWidget(view_);
			hide();
		}

		void Update(bool shown)
		{
			auto panel = shown ? LastOperation(panel_.app.editor) : std::nullopt;
			shown_ = panel.has_value();
			if (panel)
				view_->Show({}, {std::move(*panel)});
			Place();
		}

		void Place()
		{
			const auto& look = Look::Get();
			layout()->activate();
			const int tall = sizeHint().height();
			setGeometry(look.Px(12), panel_.height() - look.Px(12) - tall, look.Px(268), tall);
			Fit();
		}

		/// Only where there's still a view beside and above it
		void Fit()
		{
			const auto& look = Look::Get();
			setVisible(shown_ && panel_.width() - (panel_.state.sidebar ? look.Px(236) : 0) >= width() * 3 / 2 && panel_.height() >= height() + ViewPanel::HeaderHeight() + look.Px(24 + 60));
		}

	protected:
		void paintEvent(QPaintEvent*) override { QPainter(this).fillRect(rect(), Over(panel_.app, Color::Overlay)); }
		void mousePressEvent(QMouseEvent*) override {}

	private:
		ViewPanel& panel_;
		PropertyView* view_;
		bool shown_ = false;
	};

	ViewPanel::ViewPanel(Application& app, AreaHost& host, int area, const std::string& text) : Panel(app, host, area), state(ViewState::Parse(text))
	{
		// one that was never moved
		if (const Camera fresh; state.camera.target == fresh.target && state.camera.distance == fresh.distance)
			state.camera = StartOf(app.editor, state.camera);
		canvas_ = new ViewCanvas(*this);
		operation_ = new Operation(*this);
		header_ = new Header(*this, KindButton(this));
		canvas_->installEventFilter(this);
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

	bool ViewPanel::eventFilter(QObject*, QEvent* event)
	{
		if (event->type() == QEvent::MouseButtonPress)
			host.Use(*this);
		return false;
	}

	void ViewPanel::Tell(Editor::What what)
	{
		if (what == Editor::What::Rows || what == Editor::What::Pictures)
			return;
		if (what == Editor::What::Map)
			state.camera = StartOf(app.editor, state.camera);
		// a brush's settings are in the Tool tab
		if (const auto now = app.editor.mode; std::exchange(mode_, now) != now && (now == Mode::Sculpt || sculptTab_))
		{
			if (now == Mode::Sculpt)
				sculptTab_ = std::exchange(state.sidebarTab, 1);
			else
				state.sidebarTab = *std::exchange(sculptTab_, std::nullopt);
		}
		header_->Update();
		canvas_->Go();
	}

	void ViewPanel::SetOperation(bool shown)
	{
		operation_->Update(shown);
	}

	std::vector<std::string_view> ViewPanel::Places() const
	{
		if (HasGround(app.editor))
			return {"Terrain", "3D View", app.editor.mode == Mode::Sculpt ? "Sculpt" : "Object Mode", "Window"};
		if (app.editor.mode == Mode::Sculpt)
			return {"Sculpt", "3D View", "Window"};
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
		const auto& look = Look::Get();
		const bool roomy = top.width() >= Width() * 2 && top.height() >= ViewPanel::HeaderHeight() + look.Px(3 * 58);
		if (roomy)
		{
			Fill();
			raise();
		}
		setVisible(roomy);
	}

	void Sidebar::Use(ViewPanel& view)
	{
		if (used_ == &view)
			return;
		used_ = &view;
		if (!isHidden())
			Fill();
	}

	ViewPanel& Sidebar::Used() const
	{
		const auto used = std::ranges::find(views, used_);
		return used != views.end() ? **used : *top_;
	}

	void Sidebar::Fill()
	{
		if (!top_)
			return;
		auto panels = SidebarPanels(app_.editor, Used().state, top_->state.sidebarTab);
		filled_ = !panels.empty();
		view_->Show({}, std::move(panels));
		Fit();
	}

	int Sidebar::Width() const
	{
		const auto& look = Look::Get();
		return std::clamp(top_->width() / 3, look.Px(180), look.Px(236));
	}

	void Sidebar::Fit()
	{
		if (!top_)
			return;
		const auto& look = Look::Get();
		// only the tabs when there's nothing in this one
		const int wide = filled_ ? Width() : look.Px(24);
		// not over the menus of the view under it, unless there's hardly any room
		const int above = top_->height() - ViewPanel::HeaderHeight(), whole = std::max(0, group_.height() - ViewPanel::HeaderHeight());
		const int most = above >= look.Px(200) ? above : whole;
		if (view_->layout())
			view_->layout()->activate();
		const int inside = filled_ ? view_->sizeHint().height() + look.Px(18) : 0;
		const int tall = std::min(most, std::max(look.Px(3 * 58), inside));
		const QRect to(group_.right() + 1 - wide, group_.y() + ViewPanel::HeaderHeight(), wide, tall);
		if (geometry() != to)
			setGeometry(to);
		scroll_->setVisible(filled_);
		scroll_->setGeometry(look.Px(10), look.Px(8), std::max(0, wide - look.Px(40)), std::max(0, tall - look.Px(8)));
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
		app_.SetCurrent(&Used());
	}
}
