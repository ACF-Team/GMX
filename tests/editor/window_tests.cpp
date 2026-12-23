// The editor's window, worked with made up mouse and keyboard events. Pictures of it go in the folder GMX_EDITOR_PICTURES
// names, when it does

#include "editor_qt/area_host.h"
#include "editor_qt/logic/sample.h"
#include "editor_qt/look.h"
#include "editor_qt/object_panel.h"
#include "editor_qt/preferences.h"
#include "editor_qt/properties_panel.h"
#include "editor_qt/view_panel.h"
#include "editor_qt/widgets.h"
#include "editor_qt/windows.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>

using namespace gmx::editor;

namespace
{
	int failures = 0;

	void Check(bool right, const char* what, int line)
	{
		if (!right)
		{
			std::printf("line %d: %s\n", line, what);
			++failures;
		}
	}
#define CHECK(what) Check(static_cast<bool>(what), #what, __LINE__)

	void Settle(Application& app)
	{
		for (int i = 0; i < 5; ++i)
		{
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			QCoreApplication::processEvents();
			app.Flush();
		}
	}

	void Mouse(QWidget& widget, QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons, Qt::KeyboardModifiers keys = {})
	{
		QMouseEvent event(type, at, widget.mapToGlobal(at), button, buttons, keys);
		QCoreApplication::sendEvent(&widget, &event);
	}

	void Drag(QWidget& widget, QPointF from, QPointF to, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers keys = {})
	{
		// where it is on the screen stays the same when the widget moves
		const auto start = widget.mapToGlobal(from), end = widget.mapToGlobal(to);
		auto send = [&](QEvent::Type type, QPointF global, Qt::MouseButton which, Qt::MouseButtons buttons) {
			QMouseEvent event(type, widget.mapFromGlobal(global), global, which, buttons, keys);
			QCoreApplication::sendEvent(&widget, &event);
		};
		send(QEvent::MouseButtonPress, start, button, button);
		for (int i = 1; i <= 10; ++i)
			send(QEvent::MouseMove, start + (end - start) * i / 10.0, Qt::NoButton, button);
		send(QEvent::MouseButtonRelease, end, button, Qt::NoButton);
	}

	void Click(QWidget& widget, QPointF at, Qt::KeyboardModifiers keys = {})
	{
		Mouse(widget, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton, keys);
		Mouse(widget, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton, keys);
	}

	void Press(QWidget& widget, int key, Qt::KeyboardModifiers keys = {}, const QString& text = {})
	{
		QKeyEvent event(QEvent::KeyPress, key, keys, text);
		QCoreApplication::sendEvent(&widget, &event);
	}

	void Wheel(QWidget& widget, QPointF at, QPoint delta, Qt::KeyboardModifiers keys = {})
	{
		QWheelEvent event(at, widget.mapToGlobal(at), {}, delta, Qt::NoButton, keys, Qt::NoScrollPhase, false);
		QCoreApplication::sendEvent(&widget, &event);
	}

	class Pictures
	{
	public:
		Pictures() : folder_(qEnvironmentVariable("GMX_EDITOR_PICTURES")) {}

		void Take(Application& app, const QString& name) const { Take(app, name, app.Main()); }

		void Take(Application& app, const QString& name, QWidget& window) const
		{
			Settle(app);
			auto picture = window.grab();
			if (auto* tip = TipShown())
			{
				QPainter painter(&picture);
				painter.drawPixmap(window.mapFromGlobal(tip->pos()), tip->grab());
			}
			if (!folder_.isEmpty())
				picture.save(QDir(folder_).filePath(name + ".png"));
		}

	private:
		QString folder_;
	};

	template <class T>
	std::vector<T*> InsideOf(const QWidget& widget)
	{
		std::vector<T*> found;
		for (auto* child : widget.findChildren<QWidget*>())
		{
			if (auto* right = dynamic_cast<T*>(child))
				found.push_back(right);
		}
		return found;
	}

	template <class T>
	T* PanelOfKind(Application& app)
	{
		for (auto* host : app.Hosts())
		{
			for (const auto& placed : host->All().Place({0, 0, 1000, 1000}))
			{
				if (auto* panel = dynamic_cast<T*>(host->PanelOf(placed.id)))
					return panel;
			}
		}
		return nullptr;
	}

	/// As the system gives them to a window, before any widget has them
	void DragCorner(AreaHost& host, QPoint from, QPoint to, Qt::KeyboardModifiers keys = {})
	{
		auto* window = host.window()->windowHandle();
		auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
			const auto global = host.mapToGlobal(at);
			QMouseEvent event(type, window->mapFromGlobal(global), global, button, buttons, keys);
			QCoreApplication::sendEvent(window, &event);
		};
		send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
		for (int i = 1; i <= 10; ++i)
			send(QEvent::MouseMove, QPointF(from) + QPointF(to - from) * i / 10.0, Qt::NoButton, Qt::LeftButton);
		send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
	}

	void ViewTests(Application& app)
	{
		auto* view = PanelOfKind<ViewPanel>(app);
		auto& canvas = view->Canvas();
		auto& camera = view->state.camera;
		const auto start = camera;
		const QPointF middle(canvas.width() / 2.0, canvas.height() / 2.0);
		app.SetCurrent(view);

		Drag(canvas, middle, middle + QPointF(50, 0), Qt::MiddleButton);
		CHECK(std::abs(camera.yaw - (start.yaw - 20.0)) < 1e-9);
		CHECK(camera.target == start.target);
		Drag(canvas, middle, middle + QPointF(50, 20), Qt::MiddleButton, Qt::ShiftModifier);
		CHECK(camera.target != start.target);
		Wheel(canvas, middle + QPointF(100, 50), {0, 120});
		CHECK(camera.distance < start.distance);

		Press(canvas, Qt::Key_1, Qt::KeypadModifier);
		CHECK(camera.Name() == "Front Orthographic");
		Press(canvas, Qt::Key_1, Qt::KeypadModifier | Qt::ControlModifier);
		CHECK(camera.Name() == "Back Orthographic");
		Press(canvas, Qt::Key_3, Qt::KeypadModifier);
		CHECK(camera.Name() == "Right Orthographic");
		// Alt has it come sideways
		Wheel(canvas, middle, {120, 0}, Qt::AltModifier);
		CHECK(!camera.CutName().empty());
		Drag(canvas, middle, middle + QPointF(30, 30), Qt::MiddleButton);
		CHECK(camera.Name() == "User Orthographic");
		Press(canvas, Qt::Key_5, Qt::KeypadModifier);
		CHECK(!camera.orthographic);
		Press(canvas, Qt::Key_Home);
		Press(canvas, Qt::Key_Period, Qt::KeypadModifier);
		CHECK(std::abs(camera.target.x + 144.0) < 1e-6);

		// the front of an axis, then its back
		Press(canvas, Qt::Key_7, Qt::KeypadModifier);
		Settle(app);
		const auto& look = Look::Get();
		const QPointF axes(canvas.width() - look.Px(236 + 10 + 46), look.Px(44 + 46));
		Click(canvas, axes);
		CHECK(camera.Name() == "Bottom Orthographic");
		Settle(app);
		Click(canvas, axes + QPointF(look.Px(32), 0));
		CHECK(camera.Name() == "Right Orthographic");

		// the door again, from the front
		camera = start;
		camera.target = {-144.0, -57.0, 94.0};
		camera.pitch = 0.0;
		camera.yaw = 90.0;
		canvas.Go();
		app.editor.Select({}, false);
		Click(canvas, middle);
		CHECK(app.editor.Active() && app.editor.Active()->name == "Walls");
		app.editor.commands.Run("object.hide");
		Click(canvas, middle);
		CHECK(app.editor.Active() && app.editor.Active()->name == "Roll-up door");
		app.editor.commands.Run("edit.undo");
		camera = start;

		const bool sidebar = view->state.sidebar;
		Press(canvas, Qt::Key_N);
		CHECK(view->state.sidebar != sidebar);
		Press(canvas, Qt::Key_N);
		Settle(app);
	}

	void NumberTests(Application& app)
	{
		double value = 10.0;
		int drags = 0, sets = 0;
		Property property;
		property.kind = Property::Kind::Number;
		property.value = value;
		property.min = 0.0;
		property.max = 100.0;
		property.set = [&](const Value& to, bool again) {
			value = std::get<double>(to);
			drags += again;
			++sets;
		};
		QWidget window;
		window.setAttribute(Qt::WA_DontShowOnScreen);
		window.resize(300, 100);
		auto* first = new NumberField(&window, property);
		auto* second = new NumberField(&window, property);
		first->setGeometry(0, 0, 100, 24);
		second->setGeometry(0, 30, 100, 24);
		window.show();
		Drag(*first, {50, 12}, {90, 12});
		CHECK(std::abs(value - 14.0) < 1e-9);
		CHECK(drags == sets - 1);
		Drag(*first, {50, 12}, {-900, 12});
		CHECK(value == 0.0);
		Drag(*first, {50, 12}, {150, 12}, Qt::LeftButton, Qt::ShiftModifier);
		CHECK(std::abs(value - 1.0) < 1e-9);
		property.atEnd = true;
		first->Set(property);
		sets = 0;
		Drag(*first, {50, 12}, {90, 12});
		CHECK(sets == 1);
		property.atEnd = false;
		first->Set(property);

		auto type = [&](NumberField& field, const char* text, int end) {
			Click(field, {50, 12});
			CHECK(field.Typing());
			// one that's done goes a little later
			auto* line = field.findChildren<QLineEdit*>().last();
			for (const char* c = text; *c; ++c)
				Press(*line, 0, {}, QString(*c));
			Press(*line, end);
		};
		type(*first, "12*4", Qt::Key_Return);
		CHECK(value == 48.0);
		CHECK(!first->Typing());
		type(*first, "7", Qt::Key_Escape);
		CHECK(value == 48.0);
		type(*first, "nonsense", Qt::Key_Return);
		CHECK(value == 48.0);
		type(*first, "500", Qt::Key_Tab);
		CHECK(value == 100.0);
		CHECK(second->Typing());
		Settle(app);
	}

	void AreaTests(Application& app)
	{
		auto& host = app.Main().Host();
		const auto text = host.Text();
		const auto count = host.All().Count();
		auto* view = PanelOfKind<ViewPanel>(app);
		const auto place = view->geometry();

		// from a corner into itself splits
		DragCorner(host, place.topLeft() + QPoint(2, 2), place.topLeft() + QPoint(place.width() / 2, 40));
		Settle(app);
		CHECK(host.All().Count() == count + 1);
		CHECK(host.All().Groups("view").size() == 1 && host.All().Groups("view")[0].size() == 2);

		// onto the middle of another joins
		view = PanelOfKind<ViewPanel>(app);
		const int other = host.PanelAt(place.topRight() - QPoint(20, -20))->area;
		DragCorner(host, view->geometry().topLeft() + QPoint(2, 2), host.RectOf(other).center());
		Settle(app);
		CHECK(host.All().Count() == count);

		// with Ctrl they change places
		const auto kindAt = [&](QPoint at) { return host.All().Find(host.PanelAt(at)->area)->kind; };
		const QPoint low(place.x() + 20, host.height() - 20);
		CHECK(kindAt({20, 60}) == "view" && kindAt(low) == "browser");
		DragCorner(host, place.topLeft() + QPoint(2, 2), low, Qt::ControlModifier);
		Settle(app);
		CHECK(kindAt({20, 60}) == "browser" && kindAt(low) == "view");
		DragCorner(host, place.topLeft() + QPoint(2, 2), low, Qt::ControlModifier);
		Settle(app);

		// its edge
		const auto edges = host.All().Edges({0, 0, host.width(), host.height()});
		const auto edge = *std::ranges::find_if(edges, [](const Areas::Edge& each) { return !each.sideways; });
		const QPointF at(edge.rect.x + 1, edge.rect.y + edge.rect.height / 2.0);
		const auto before = host.RectOf(host.PanelAt({5, 60})->area).width();
		Drag(host, at, at - QPointF(100, 0));
		CHECK(host.RectOf(host.PanelAt({5, 60})->area).width() == before - 100);

		// out of the window, and back
		const auto windows = app.Hosts().size();
		auto* objects = PanelOfKind<ObjectPanel>(app);
		host.PullOut(objects->area, app.Main().geometry().topRight() + QPoint(100, 100), false);
		Settle(app);
		CHECK(app.Hosts().size() == windows + 1);
		CHECK(host.All().Count() == count - 1);
		auto* out = app.Hosts().back();
		const int pulled = out->All().Place({0, 0, 10, 10}).front().id;
		AreaHost::Plan plan{AreaHost::Plan::What::Move, &host, host.PanelAt({5, 60})->area, Areas::Where::Right, false, 0.5};
		out->Do(pulled, plan, {});
		Settle(app);
		CHECK(app.Hosts().size() == windows);
		CHECK(host.All().Count() == count);

		host.Set(std::move(*Areas::Parse(text)));
		Settle(app);
		CHECK(host.Text() == text);
		view = PanelOfKind<ViewPanel>(app);
		app.SetCurrent(view);
		app.Run("view.quad");
		CHECK(host.All().Groups("view")[0].size() == 4);
		app.SetCurrent(PanelOfKind<ViewPanel>(app));
		app.Run("view.quad");
		CHECK(host.All().Count() == count);
		app.SetCurrent(PanelOfKind<ViewPanel>(app));
		app.Run("area.maximize");
		CHECK(PanelOfKind<ViewPanel>(app)->width() == host.width());
		app.Run("area.maximize");
		app.Main().SetLayout("Modeling");
		app.Main().SetLayout("Layout");
		CHECK(host.All().Count() == count);
		host.Set(std::move(*Areas::Parse(text)));
		Settle(app);
	}

	/// Moves with the button held, and leaves it so
	void Hold(QWidget& widget, QPointF from, QPointF to)
	{
		Mouse(widget, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
		for (int i = 1; i <= 10; ++i)
			Mouse(widget, QEvent::MouseMove, from + (to - from) * i / 10.0, Qt::NoButton, Qt::LeftButton);
	}

	void PressInWindow(QWidget& widget, int key)
	{
		QKeyEvent event(QEvent::KeyPress, key, {});
		QCoreApplication::sendEvent(widget.window()->windowHandle(), &event);
	}

	template <class T>
	T* Named(const QWidget& in, const char* tip)
	{
		for (auto* widget : InsideOf<T>(in))
		{
			if (widget->property("tipName").toString() == tip)
				return widget;
		}
		return nullptr;
	}

	void CancelTests(Application& app)
	{
		auto& host = app.Main().Host();
		const auto text = host.Text();
		// an edge
		const auto edges = host.All().Edges({0, 0, host.width(), host.height()});
		const auto edge = *std::ranges::find_if(edges, [](const Areas::Edge& each) { return !each.sideways; });
		const QPointF at(edge.rect.x + 1, edge.rect.y + edge.rect.height / 2.0);
		Hold(host, at, at - QPointF(200, 0));
		CHECK(host.Text() != text);
		PressInWindow(host, Qt::Key_Escape);
		CHECK(host.Text() == text);
		Mouse(host, QEvent::MouseMove, at - QPointF(300, 0), Qt::NoButton, Qt::LeftButton);
		Mouse(host, QEvent::MouseButtonRelease, at - QPointF(300, 0), Qt::LeftButton, Qt::NoButton);
		CHECK(host.Text() == text);
		// what it pushes on its way comes back with it
		Hold(host, at, at - QPointF(at.x(), 0));
		Mouse(host, QEvent::MouseMove, at, Qt::NoButton, Qt::LeftButton);
		Mouse(host, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
		CHECK(host.Text() == text);

		// a corner
		auto* window = host.window()->windowHandle();
		auto send = [&](QEvent::Type type, QPointF local, Qt::MouseButton button, Qt::MouseButtons buttons) {
			const auto global = host.mapToGlobal(local);
			QMouseEvent event(type, window->mapFromGlobal(global), global, button, buttons, {});
			QCoreApplication::sendEvent(window, &event);
		};
		const auto corner = PanelOfKind<ViewPanel>(app)->geometry().topLeft() + QPoint(2, 2);
		send(QEvent::MouseButtonPress, corner, Qt::LeftButton, Qt::LeftButton);
		send(QEvent::MouseMove, corner + QPoint(300, 40), Qt::NoButton, Qt::LeftButton);
		CHECK(host.HoldsCorner());
		PressInWindow(host, Qt::Key_Escape);
		CHECK(!host.HoldsCorner());
		send(QEvent::MouseButtonRelease, corner + QPoint(300, 40), Qt::LeftButton, Qt::NoButton);
		Settle(app);
		CHECK(host.Text() == text);

		// the tools
		auto* tools = app.Main().findChild<QWidget*>("tools");
		const int was = tools->x();
		Hold(*tools, {20, 6}, {400, 300});
		CHECK(tools->isWindow());
		PressInWindow(app.Main(), Qt::Key_Escape);
		Settle(app);
		CHECK(!tools->isWindow() && tools->isVisible() && tools->x() == was);
	}

	void LayoutTests(Application& app)
	{
		auto& host = app.Main().Host();
		const auto text = host.Text();

		// a join leaves everything else where it is
		auto placed = [&](const char* kind) {
			for (const auto& each : host.All().Place({0, 0, host.width(), host.height()}))
			{
				if (host.All().Find(each.id)->kind == kind)
					return each;
			}
			return Areas::Placed{};
		};
		const auto objects = placed("objects"), properties = placed("properties"), browser = placed("browser");
		host.Join(properties.id, objects.id);
		Settle(app);
		CHECK(placed("objects").id == 0);
		CHECK(placed("properties").rect.height == host.height() && placed("properties").rect.x == properties.rect.x);
		CHECK(placed("browser").rect == browser.rect);
		app.Run("window.reset_layout");
		Settle(app);
		CHECK(host.All().Count() == 4);

		// another kind and back has the same camera
		auto* view = PanelOfKind<ViewPanel>(app);
		const int area = view->area;
		view->state.camera.target = {1.0, 2.0, 3.0};
		const auto camera = view->state.camera;
		host.SetKind(area, "browser");
		Settle(app);
		host.SetKind(area, "view");
		Settle(app);
		view = PanelOfKind<ViewPanel>(app);
		CHECK(view->area == area && view->state.camera == camera);

		// four views and back, over whichever
		app.SetCurrent(view);
		app.Run("view.quad");
		Settle(app);
		for (int id : host.All().Groups("view")[0])
		{
			auto* each = static_cast<ViewPanel*>(host.PanelOf(id));
			if (each->state.camera.Name() == "Front Orthographic")
				app.SetCurrent(each);
		}
		app.Run("view.quad");
		Settle(app);
		view = PanelOfKind<ViewPanel>(app);
		CHECK(host.All().Groups("view")[0].size() == 1 && view->state.camera == camera);
		CHECK(app.Current() == view && app.editor.view == &view->state);

		// one shown alone stays so in its layout
		app.SetCurrent(view);
		app.Run("area.maximize");
		app.Main().SetLayout("Modeling");
		CHECK(host.All().Full() == 0);
		app.Main().SetLayout("Layout");
		CHECK(host.All().Full() != 0 && PanelOfKind<ViewPanel>(app)->width() == host.width());
		app.UseLook("Dark", 1.0);
		CHECK(app.Main().Host().All().Full() != 0);
		app.UseLook("Light", 1.0);
		app.SetCurrent(PanelOfKind<ViewPanel>(app));
		app.Run("area.maximize");

		Settle(app);

		// tools pulled off stay off
		auto* tools = app.Main().findChild<QWidget*>("tools");
		Drag(*tools, {20, 6}, {400, 300});
		const auto off = tools->pos();
		app.UseLook("Dark", 1.0);
		Settle(app);
		tools = app.Main().findChild<QWidget*>("tools");
		CHECK(tools->isWindow() && tools->isVisible() && tools->pos() == off);
		Drag(*tools, {20, 6}, tools->mapFromGlobal(app.Main().mapToGlobal(QPoint(5, 200))));
		CHECK(!tools->isWindow());
		app.UseLook("Light", 1.0);
		Settle(app);
		app.Main().Host().Set(std::move(*Areas::Parse(text)));
		Settle(app);
	}

	void SidebarTests(Application& app)
	{
		auto& host = app.Main().Host();
		const auto text = host.Text();
		const auto shown = [&] {
			for (auto* sidebar : InsideOf<Sidebar>(host))
			{
				if (sidebar->isVisible())
					return sidebar;
			}
			return static_cast<Sidebar*>(nullptr);
		};
		const auto door = app.editor.selection.Active();
		app.editor.Select({}, false);
		Settle(app);
		// only its tabs
		CHECK(shown() && shown()->width() == Look::Get().Px(24));
		app.editor.Select(door, false);
		Settle(app);
		CHECK(shown() && shown()->width() == Look::Get().Px(236));

		// the View tab is about the view that was clicked last
		app.SetCurrent(PanelOfKind<ViewPanel>(app));
		app.Run("view.quad");
		Settle(app);
		Click(*shown(), {shown()->width() - 5.0, double(Look::Get().Px(58 * 2.5))});
		Settle(app);
		std::vector<ViewPanel*> views;
		for (int id : host.All().Groups("view")[0])
			views.push_back(static_cast<ViewPanel*>(host.PanelOf(id)));
		for (auto* view : views)
		{
			Click(view->Canvas(), {view->width() / 2.0, view->height() - 20.0});
			Settle(app);
			app.SetCurrent(views.front());
			auto* field = InsideOf<NumberField>(*shown()).front();
			const double was = view->state.camera.fov;
			Drag(*field, {20, 12}, {60, 12});
			CHECK(view->state.camera.fov != was);
			view->state.camera.fov = was;
			Settle(app);
		}
		// not over a view it would cover most of
		app.Main().resize(900, 600);
		Settle(app);
		CHECK(!shown());
		app.Main().resize(1920, 1052);
		host.Set(std::move(*Areas::Parse(text)));
		app.editor.Select(door, false);
		Settle(app);
	}

	void NarrowTests(Application& app)
	{
		// every width has the menus, shading and overlays somewhere
		auto& host = app.Main().Host();
		const auto text = host.Text();
		host.Set(*Areas::Parse("view{}"));
		Settle(app);
		auto* view = PanelOfKind<ViewPanel>(app);
		for (int width = 1500; width >= 120; width -= 20)
		{
			view->resize(width, 400);
			int end = 0;
			bool menus = false;
			std::vector<Button*> buttons;
			for (auto* button : InsideOf<Button>(*view))
			{
				if (!button->isVisible())
					continue;
				buttons.push_back(button);
				end = std::max(end, button->mapTo(view, QPoint(button->width(), 0)).x());
				CHECK(button->width() >= button->sizeHint().width());
				menus = menus || (button->menu && button->property("tipName").toString().isEmpty());
			}
			CHECK(menus);
			CHECK(end <= width);
			for (auto* a : buttons)
			{
				for (auto* b : buttons)
				{
					const QRect one(a->mapTo(view, QPoint()), a->size()), other(b->mapTo(view, QPoint()), b->size());
					CHECK(a == b || !one.intersects(other));
				}
			}
		}
		host.Set(std::move(*Areas::Parse(text)));
		Settle(app);

		// the bars too
		for (double scale : {1.0, 1.25, 1.5, 2.0})
		{
			app.UseLook("Light", scale);
			for (int width : {640, 900, 1280, 1920})
			{
				app.Main().resize(width, 700);
				Settle(app);
				for (auto* button : InsideOf<Button>(app.Main()))
				{
					if (!button->isVisible() || app.Main().Host().isAncestorOf(button))
						continue;
					// a pixel is rounding
					CHECK(button->width() + 1 >= button->sizeHint().width());
					CHECK(button->mapTo(&app.Main(), QPoint(button->width(), 0)).x() <= app.Main().width());
				}
			}
		}
		app.UseLook("Light", 1.0);
		app.Main().resize(1920, 1052);
		Settle(app);
	}

	void PropertyTests(Application& app)
	{
		// nothing's cut off, whatever the width
		app.UseLook("Light", 1.5);
		for (int width : {1900, 1100, 960})
		{
			app.Main().resize(width, 900);
			Settle(app);
			auto* panel = PanelOfKind<PropertiesPanel>(app);
			int fields = 0;
			for (auto* field : InsideOf<Field>(*panel))
			{
				if (!field->isVisible() || dynamic_cast<NumberField*>(field) == nullptr)
					continue;
				++fields;
				CHECK(field->width() >= Look::Get().Px(40));
				CHECK(field->mapTo(panel, QPoint(field->width(), 0)).x() <= panel->width());
			}
			CHECK(fields > 0);
		}
		app.UseLook("Light", 1.0);
		app.Main().resize(1920, 1052);
		Settle(app);
	}

	void LowTests(Application& app)
	{
		// every tool can be reached in a low window
		app.editor.commands.Run("mode.edit");
		for (int height : {1052, 700, 500, 400})
		{
			app.Main().resize(1200, height);
			Settle(app);
			auto* tools = app.Main().findChild<QWidget*>("tools");
			int bottom = 0;
			for (auto* button : InsideOf<Button>(*tools))
				bottom = std::max(bottom, button->geometry().bottom());
			CHECK(bottom > 0 && bottom < tools->height());
			CHECK((tools->width() == Look::Get().Px(40)) == (height > 700));
		}
		app.editor.commands.Run("mode.object");
		app.Main().resize(1920, 1052);
		Settle(app);
	}

	void MenuTests(Application& app)
	{
		// ticking several without opening it again
		auto* view = PanelOfKind<ViewPanel>(app);
		app.SetCurrent(view);
		QMenu menu;
		menu.setAttribute(Qt::WA_DontShowOnScreen);
		Named<Button>(*view, "Viewport Overlays")->menu(menu);
		menu.popup({});
		const bool grid = view->state.grid, axes = view->state.axes;
		for (const auto* name : {"Grid", "Axes"})
		{
			for (auto* action : menu.actions())
			{
				if (action->text() != name)
					continue;
				Click(menu, menu.actionGeometry(action).center());
				Settle(app);
				CHECK(menu.isVisible());
				CHECK(action->isChecked() == !grid);
			}
		}
		CHECK(view->state.grid == !grid && view->state.axes == !axes);
		menu.close();
		app.Run("view.grid");
		app.Run("view.axes");
		Settle(app);

		// what isn't made yet can't be picked
		CHECK(!Named<Button>(app.Main(), "Knife") && !Named<Button>(app.Main(), "Block Tool")->isEnabled());
		CHECK(Named<Button>(app.Main(), "Tweak")->isEnabled());

		// a filter that's on shows
		auto* panel = PanelOfKind<ObjectPanel>(app);
		QMenu kinds;
		Named<Button>(*panel, "Filter")->menu(kinds);
		const auto rows = app.editor.Tree().RowCount();
		kinds.actions()[0]->trigger();
		Settle(app);
		CHECK(app.editor.Tree().RowCount() != rows);
		const auto state = panel->State();
		CHECK(state.starts_with("0111"));
		app.Main().Host().Again();
		Settle(app);
		CHECK(PanelOfKind<ObjectPanel>(app)->State() == state);
		QMenu again;
		Named<Button>(*PanelOfKind<ObjectPanel>(app), "Filter")->menu(again);
		CHECK(!again.actions()[0]->isChecked());
		again.actions()[0]->trigger();
		Settle(app);
		CHECK(app.editor.Tree().RowCount() == rows);
	}

	/// Everything's where it was the next time
	void RestartTests()
	{
		QTemporaryDir folder;
		const auto start = [&](const std::function<void(Application&)>& fn) {
			Application app(folder.path());
			app.background = true;
			app.Main().setAttribute(Qt::WA_DontShowOnScreen);
			app.Show(app.Main());
			Settle(app);
			fn(app);
			app.SavePreferences();
		};
		QPoint at;
		start([&](Application& app) {
			auto& host = app.Main().Host();
			app.Main().setGeometry(40, 50, 1300, 800);
			host.PullOut(PanelOfKind<ObjectPanel>(app)->area, app.Main().geometry().center(), false);
			app.Hosts().back()->window()->setGeometry(200, 210, 400, 500);
			CHECK(host.All().Count() == 3);
			auto* tools = app.Main().findChild<QWidget*>("tools");
			Drag(*tools, {20, 6}, tools->mapFromGlobal(app.Main().mapToGlobal(QPoint(app.Main().width() - 5, 200))));
			CHECK(tools->x() > 600);
			Drag(*tools, {20, 6}, {-300, 300});
			CHECK(tools->isWindow());
			app.editor.SetSpeed(300.0);
			Settle(app);
			at = tools->pos();
		});
		for (int i = 0; i < 2; ++i)
		{
			start([&](Application& app) {
				CHECK(app.Main().geometry() == QRect(40, 50, 1300, 800));
				CHECK(app.Hosts().size() == 2);
				CHECK(app.Hosts().back()->window()->geometry() == QRect(200, 210, 400, 500));
				CHECK(app.Hosts().back()->Text().starts_with("objects{"));
				CHECK(app.Main().Host().All().Count() == 3);
				CHECK(app.Main().findChild<QWidget*>("tools")->isWindow() && app.Main().findChild<QWidget*>("tools")->pos() == at);
				CHECK(app.Hosts().back()->window()->focusWidget() == app.Hosts().back()->window());
				CHECK(app.editor.speed == 300.0);
			});
		}
	}

	void ToolTests(Application& app)
	{
		auto* tools = app.Main().findChild<QWidget*>("tools");
		const auto right = app.Main().mapToGlobal(QPoint(app.Main().width() - 5, 200));
		CHECK(!tools->isWindow());
		Drag(*tools, {20, 6}, {400, 300});
		CHECK(tools->isWindow());
		Drag(*tools, {20, 6}, tools->mapFromGlobal(right));
		CHECK(!tools->isWindow() && tools->isVisible());
		Settle(app);
		CHECK(tools->x() > app.Main().width() / 2);
		app.Run("view.toolbar");
		CHECK(!tools->isVisible());
		app.Run("view.toolbar");
		CHECK(tools->isVisible());
	}

	/// Counts what a view asks for
	struct FakePicture : ViewPicture
	{
		static inline int drawn = 0;
		static inline ViewFrame last;
		static inline ViewShapes shapes;
		static inline bool overlaid = false;

		bool HasLevel() const override { return false; }
		bool Draw(const ViewFrame& frame) override
		{
			++drawn;
			last = frame;
			shapes = *frame.shapes;
			overlaid = std::any_of(frame.overlay, frame.overlay + static_cast<std::ptrdiff_t>(frame.width) * frame.height, [](std::uint32_t pixel) { return pixel != 0; });
			return false;
		}
	};

	void PictureTests(Application& app)
	{
		app.makePicture = [] { return std::make_unique<FakePicture>(); };
		app.Main().Host().Again();
		Settle(app);
		auto* view = PanelOfKind<ViewPanel>(app);
		view->Canvas().grab();
		CHECK(FakePicture::drawn > 0);
		CHECK(FakePicture::last.window != nullptr);
		CHECK(FakePicture::last.width == view->width() && FakePicture::last.height == view->height());
		CHECK(FakePicture::last.camera == view->state.camera);
		CHECK(FakePicture::overlaid);
		CHECK(!FakePicture::shapes.triangles.empty() && !FakePicture::shapes.lines.empty());
		CHECK(FakePicture::shapes.over.size() == app.editor.SelectedObjects() * 12);
		app.makePicture = nullptr;
		app.Main().Host().Again();
		Settle(app);
	}

	void ObjectListTests(Application& app)
	{
		auto* panel = PanelOfKind<ObjectPanel>(app);
		auto* list = InsideOf<ObjectList>(*panel).front();
		auto* port = list->viewport();
		auto& editor = app.editor;
		const int row = Look::Get().Px(24);
		auto at = [&](int i, int x) { return QPointF(x, i * row + row / 2.0); };
		const auto name = [&](std::size_t i) { return editor.Tree().At(i).object->name.Str(); };
		const auto find = [&](const char* text) {
			for (int i = 0; i < static_cast<int>(editor.Tree().RowCount()); ++i)
			{
				if (name(static_cast<std::size_t>(i)) == text)
					return i;
			}
			return -1;
		};
		const auto door = editor.selection.Active();
		Click(*port, at(find("Walls"), 90));
		CHECK(editor.Active()->name == "Walls");
		Click(*port, at(find("Walls") - 2, 90), Qt::ShiftModifier);
		CHECK(editor.selection.Size() == 3);
		const auto rows = editor.Tree().RowCount();
		Click(*port, at(find("Street"), 16));
		CHECK(editor.Tree().RowCount() == rows - 4);
		Click(*port, at(find("Street"), 16));
		const int walls = find("Walls");
		const auto id = editor.Tree().At(static_cast<std::size_t>(walls)).object->id;
		Click(*port, at(walls, port->width() - 16));
		CHECK(editor.Map().Objects().Find(id)->hidden);
		editor.commands.Run("edit.undo");
		// into another folder and back
		Click(*port, at(find("Walls"), 90));
		Drag(*port, at(find("Walls"), 90), at(find("Street"), 90));
		CHECK(editor.Map().Objects().Find(editor.Map().Objects().Find(id)->folder)->name == "Street");
		editor.commands.Run("edit.undo");
		editor.Select(door, false);
		Settle(app);
	}

	void MapFileTests(Application& app)
	{
		QTemporaryDir folder;
		const auto path = std::filesystem::path(folder.filePath("street.gmxmap").toStdU16String());
		auto wait = [&](const bool& done) {
			QElapsedTimer time;
			time.start();
			while (!done && time.elapsed() < 20000)
				QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
			CHECK(done);
		};
		app.NewMap();
		app.editor.Map().Do("Add", [](Document::Draft& draft) { SampleMap()->Objects().ForEach([&](const ObjectPtr& object) { draft.Put(*object); }); });
		CHECK(app.editor.Changed());
		CHECK(app.editor.ObjectCount() == 226);
		bool saved = false;
		app.editor.Save(path, [&](const auto& result) { saved = result.has_value(); });
		wait(saved);
		CHECK(!app.editor.Changed());
		// done after the last save, comes back
		app.editor.Map().Do("Rename", [&](Document::Draft& draft) {
			auto object = *app.editor.Tree().At(0).object;
			object.name = "Another name";
			draft.Put(object);
		});
		app.editor.File()->Wait();
		app.NewMap();
		bool opened = false;
		app.OpenMap(path, [&](bool right) { opened = right; });
		wait(opened);
		CHECK(app.editor.ObjectCount() == 226);
		CHECK(app.editor.Name() == "street.gmxmap");
		CHECK(app.editor.File()->Recovered() == 1);
		CHECK(app.editor.Tree().At(0).object->name == "Another name");
		app.editor.Discard();
		opened = false;
		app.OpenMap(path, [&](bool right) { opened = right; });
		wait(opened);
		CHECK(app.editor.File()->Recovered() == 0);
		app.NewMap();
		Settle(app);
	}

	void Speed(Application& app, std::size_t crates)
	{
		QElapsedTimer time;
		auto took = [&](const char* what, int times = 1) {
			std::printf("%s: %.2f ms\n", what, static_cast<double>(time.nsecsElapsed()) / 1.0e6 / times);
			time.restart();
		};
		time.start();
		OpenSample(app.editor, crates);
		took("made up map");
		Settle(app);
		took("shown");
		auto* panel = PanelOfKind<ObjectPanel>(app);
		auto* list = InsideOf<ObjectList>(*panel).front();
		auto* view = PanelOfKind<ViewPanel>(app);
		Id crate, folder;
		app.editor.Map().Objects().ForEach([&](const ObjectPtr& object) {
			if (object->name == "crate_1")
				crate = object->id;
			if (object->name == "Crates")
				folder = object->id;
		});
		app.editor.Tree().SetOpen(folder, true, true);
		list->Update();
		time.restart();
		for (int i = 0; i < 100; ++i)
		{
			list->verticalScrollBar()->setValue(list->verticalScrollBar()->maximum() / 100 * i);
			panel->grab();
		}
		took("the list, scrolled and drawn", 100);
		app.editor.Select(crate, false);
		app.Flush();
		took("select one");
		for (int i = 0; i < 100; ++i)
		{
			app.editor.ChangeObject("Move", i > 0, crate, [&](Object& object) { object.placement.origin.x += i; });
			app.Flush();
		}
		took("drag one", 100);
		for (int i = 0; i < 10; ++i)
			view->grab();
		took("a view, drawn", 10);
		app.Run("select.all");
		took("select all, the map");
		app.Flush();
		took("select all");
		for (int i = 0; i < 10; ++i)
			view->grab();
		took("a view with all selected, drawn", 10);
		InsideOf<SearchField>(*panel).front()->setText("crate_77");
		app.Flush();
		panel->grab();
		took("search");
		InsideOf<SearchField>(*panel).front()->clear();
	}
}

int main(int argc, char** argv)
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QApplication qt(argc, argv);
	QApplication::setStyle("Fusion");
	{
		Application app{QString()};
		app.background = true;
		app.Main().setAttribute(Qt::WA_DontShowOnScreen);
		app.Main().resize(1920, 1052);
		app.Show(app.Main());
		OpenSample(app.editor);
		Settle(app);
		if (qt.arguments().value(1) == "-speed")
		{
			Speed(app, qt.arguments().value(2, "1000000").toULongLong());
			return 0;
		}
		const Pictures pictures;
		for (const char* theme : {"Light", "Dark"})
		{
			app.UseLook(theme, 1.0);
			Settle(app);
			const auto prefix = QString(theme).toLower() + "_";
			for (const auto& layout : MainWindow::Layouts())
			{
				app.Main().SetLayout(layout);
				pictures.Take(app, prefix + Q(layout).toLower());
			}
			app.Main().SetLayout("Layout");
			Settle(app);
		}
		app.UseLook("Light", 1.0);
		Settle(app);

		app.editor.MoveSelected({0, 0, 48}, false);
		Settle(app);
		for (auto* button : InsideOf<Button>(app.Main()))
		{
			if (button->property("tipName").toString() == "Hide Unselected" && button->isVisible())
				ShowTip({button->mapToGlobal(QPoint()), button->size()}, "Hide Unselected", button->property("tipKey").toString());
		}
		pictures.Take(app, "light_moved");
		HideTip();
		app.Run("edit.undo");
		app.OpenPreferences("Game Data");
		for (const char* section : {"Game Data", "Interface", "Themes", "Keymap", "Navigation"})
		{
			app.OpenPreferences(section);
			pictures.Take(app, QString("preferences_") + QString(section).toLower().replace(' ', '_'), *app.Preferences());
		}
		delete app.Preferences();

		app.editor.Tree().Visit(0, 100, [&](std::size_t, const ObjectTree::Row& row) {
			if (row.object->name == "Walls")
				app.editor.selection.Only(row.object->id);
		});
		app.editor.Tell(Editor::What::Selection);
		app.editor.commands.Run("mode.edit");
		app.editor.commands.Run("mesh.faces");
		app.Run("tool.extrude");
		auto* properties = PanelOfKind<PropertiesPanel>(app);
		properties->Pick(Tab::Material);
		pictures.Take(app, "light_edit_mode");
		properties->Pick(Tab::Entity);
		app.editor.commands.Run("mode.object");
		app.UseLook("Light", 1.5);
		pictures.Take(app, "light_large");
		app.UseLook("Light", 1.0);
		app.Main().resize(900, 600);
		pictures.Take(app, "light_small");
		app.Main().resize(1920, 1052);
		OpenSample(app.editor);
		Settle(app);

		ViewTests(app);
		NumberTests(app);
		AreaTests(app);
		ToolTests(app);
		OpenSample(app.editor);
		app.Main().Again();
		Settle(app);
		CancelTests(app);
		LayoutTests(app);
		SidebarTests(app);
		NarrowTests(app);
		PropertyTests(app);
		LowTests(app);
		MenuTests(app);
		PictureTests(app);
		ObjectListTests(app);
		MapFileTests(app);
	}
	RestartTests();
	std::printf(failures ? "%d failed\n" : "all right\n", failures);
	return failures != 0;
}
