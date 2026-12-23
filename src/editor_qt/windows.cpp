#include "editor_qt/windows.h"

#include "editor_qt/area_host.h"
#include "editor_qt/logic/menus.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/pages.h"
#include "editor_qt/look.h"
#include "editor_qt/widgets.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QVBoxLayout>

#include <algorithm>

namespace gmx::editor
{
	namespace
	{
		/// A line between groups of buttons
		class Divider : public QWidget
		{
		public:
			Divider(QWidget* parent, bool sideways) : QWidget(parent), sideways_(sideways)
			{
				const auto& look = Look::Get();
				if (sideways)
					setFixedHeight(look.Px(13));
				else
					setFixedSize(look.Px(13), look.Px(20));
			}

		protected:
			void paintEvent(QPaintEvent*) override
			{
				const auto color = Look::Get()(Color::Line);
				if (sideways_)
					QPainter(this).fillRect(Look::Get().Px(3), height() / 2, width() - Look::Get().Px(6), 1, color);
				else
					QPainter(this).fillRect(width() / 2, 0, 1, height(), color);
			}

		private:
			bool sideways_;
		};
	}

	/// The names of the layouts
	class MainWindow::Tabs : public QWidget
	{
	public:
		Tabs(QWidget* parent, MainWindow& window) : QWidget(parent), window_(window)
		{
			int width = 0;
			for (const auto& layout : Layouts())
				width += WidthOf(layout);
			setFixedSize(width, Look::Get().Px(32));
			setMouseTracking(true);
		}

	protected:
		static int WidthOf(const std::string& layout) { return Look::Get().TextWidth(Q(layout)) + Look::Get().Px(28); }

		int At(double x) const
		{
			for (int i = 0; i < static_cast<int>(Layouts().size()); ++i)
			{
				x -= WidthOf(Layouts()[static_cast<std::size_t>(i)]);
				if (x < 0.0)
					return i;
			}
			return -1;
		}

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(this);
			int x = 0;
			for (int i = 0; i < static_cast<int>(Layouts().size()); ++i)
			{
				const auto& layout = Layouts()[static_cast<std::size_t>(i)];
				const QRect place(x, look.Px(4), WidthOf(layout), look.Px(28));
				const bool on = layout == window_.Layout();
				if (on)
					painter.fillRect(place, look(Color::Window));
				look.Text(painter, place, Q(layout), look(on || i == over_ ? Color::Text : Color::Dim), Qt::AlignHCenter);
				x += place.width();
			}
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			if (const int i = At(event->position().x()); i >= 0 && event->button() == Qt::LeftButton)
				window_.SetLayout(Layouts()[static_cast<std::size_t>(i)]);
		}

		void mouseMoveEvent(QMouseEvent* event) override
		{
			over_ = At(event->position().x());
			update();
		}

		void leaveEvent(QEvent*) override
		{
			over_ = -1;
			update();
		}

	private:
		MainWindow& window_;
		int over_ = -1;
	};

	/// Files, undo, clipboard, groups, hiding, the grid and the speed
	class MainWindow::Bar : public QWidget
	{
	public:
		Bar(QWidget* parent, Application& app) : QWidget(parent), app_(app)
		{
			const auto& look = Look::Get();
			setFixedHeight(look.Px(36));
			auto* layout = new QHBoxLayout(this);
			layout->setContentsMargins(look.Px(6), 1, look.Px(6), 0);
			layout->setSpacing(look.Px(2));
			for (const auto& group : TopBar())
			{
				for (const auto& command : group)
				{
					auto* button = CommandButton(this, app, command, true);
					layout->addWidget(button);
					buttons_.emplace_back(button, command);
					if (command == "grid.smaller")
						layout->addWidget(MakeGrid());
				}
				layout->addWidget(new Divider(this, false));
			}
			layout->addSpacing(look.Px(4));
			auto* text = new Label(this);
			layout->addWidget(text);
			layout->addSpacing(look.Px(6));
			slider_ = new Slider(this, Editor::MinSpeed, Editor::MaxSpeed);
			slider_->changed = [&app](double to) { app.editor.SetSpeed(to); };
			layout->addWidget(slider_);
			layout->addSpacing(look.Px(4));
			speed_ = new NumberField(this, Speed());
			speed_->setFixedWidth(look.Px(64));
			layout->addWidget(speed_);
			layout->addStretch(1);
			Update();
		}

		void Update()
		{
			for (const auto& [button, command] : buttons_)
			{
				button->setEnabled(app_.editor.commands.CanRun(command));
				button->SetOn(app_.editor.commands.IsOn(command));
				SetTip(*button, Q(app_.editor.commands.Find(command)->text), KeyTextOf(app_, command));
			}
			grid_->text = Q(NumberText(app_.editor.grid));
			grid_->update();
			slider_->Set(app_.editor.speed);
			speed_->Set(Speed());
		}

	protected:
		class Label : public QWidget
		{
		public:
			explicit Label(QWidget* parent) : QWidget(parent) { setFixedSize(Look::Get().TextWidth("Speed") + 2, Look::Get().Px(24)); }

		protected:
			void paintEvent(QPaintEvent*) override
			{
				QPainter painter(this);
				Look::Get().Text(painter, rect(), "Speed", Look::Get()(Color::Text));
			}
		};

		/// The grid's size, with a list of them
		class GridBox : public QWidget
		{
		public:
			GridBox(QWidget* parent, Application& app) : QWidget(parent), app_(app) { setFixedSize(Look::Get().Px(64), Look::Get().Px(24)); }

			QString text;

		protected:
			void paintEvent(QPaintEvent*) override
			{
				const auto& look = Look::Get();
				QPainter painter(this);
				painter.fillRect(rect(), look(Color::Line));
				painter.fillRect(rect().adjusted(1, 1, -1, -1), look(Color::Field));
				look.Text(painter, rect().adjusted(look.Px(9), 0, -look.Px(24), 0), text, look(Color::Text));
				look.Icon(painter, "down", QRectF(width() - look.Px(25.0), look.Px(4.0), look.Px(16.0), look.Px(16.0)), look(Color::Text));
			}

			void mousePressEvent(QMouseEvent* event) override
			{
				if (event->button() != Qt::LeftButton)
					return;
				std::vector<Choice> sizes;
				for (double size = 1.0; size <= 1024.0; size *= 2.0)
					sizes.push_back({NumberText(size), NumberText(size)});
				ChooseFrom(*this, sizes, text.toStdString(), [&app = app_](const std::string& to) { app.editor.SetGrid(*ParseNumber(to)); });
			}

		private:
			Application& app_;
		};

		QWidget* MakeGrid()
		{
			grid_ = new GridBox(this, app_);
			SetTip(*grid_, "Grid Size");
			return grid_;
		}

		Property Speed() const
		{
			Property property;
			property.kind = Property::Kind::Number;
			property.value = app_.editor.speed;
			property.min = Editor::MinSpeed;
			property.max = Editor::MaxSpeed;
			property.step = 50.0;
			property.wholeSteps = true;
			property.decimals = 0;
			property.set = [&app = app_](const Value& to, bool) { app.editor.SetSpeed(std::get<double>(to)); };
			return property;
		}

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(this);
			painter.fillRect(rect(), look(Color::Panel));
			auto line = look(Color::Line);
			line.setAlphaF(0.55f);
			painter.fillRect(0, 0, width(), 1, line);
		}

	private:
		Application& app_;
		std::vector<std::pair<Button*, std::string>> buttons_;
		GridBox* grid_ = nullptr;
		Slider* slider_;
		NumberField* speed_;
	};

	/// The tools. Its grip pulls it out into a window and back
	class MainWindow::Tools : public QWidget
	{
	public:
		Tools(QWidget* parent, Application& app) : QWidget(parent), app_(app), home_(parent)
		{
			setObjectName("tools");
			setFixedWidth(Look::Get().Px(40));
			Make();
		}

		void Update()
		{
			if (mode_ != app_.editor.mode)
				Make();
			for (const auto& [button, command] : buttons_)
				button->SetOn(app_.editor.commands.IsOn(command));
		}

	protected:
		void Make()
		{
			const auto& look = Look::Get();
			if (body_)
			{
				body_->hide();
				body_->deleteLater();
				delete layout();
			}
			buttons_.clear();
			mode_ = app_.editor.mode;
			auto* outer = new QVBoxLayout(this);
			outer->setContentsMargins(0, 0, 0, 0);
			body_ = new QWidget(this);
			outer->addWidget(body_);
			auto* layout = new QVBoxLayout(body_);
			layout->setContentsMargins(look.Px(3), look.Px(18), look.Px(3), look.Px(3));
			layout->setSpacing(0);
			bool first = true;
			for (const auto& group : gmx::editor::Tools(mode_))
			{
				if (!std::exchange(first, false))
					layout->addWidget(new Divider(body_, true));
				for (const auto& tool : group)
				{
					auto* button = CommandButton(body_, app_, tool, true);
					button->SetIconSize(20);
					layout->addWidget(button);
					buttons_.emplace_back(button, tool);
				}
			}
			layout->addStretch(1);
			body_->show();
			for (const auto& [button, command] : buttons_)
				button->SetOn(app_.editor.commands.IsOn(command));
		}

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(this);
			painter.fillRect(rect(), look(Color::Panel));
			for (int x = look.Px(10); x < width() - look.Px(8); x += look.Px(5))
				painter.fillRect(x, look.Px(5), look.Px(2), look.Px(2), look(Color::Check));
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			if (event->button() == Qt::LeftButton && event->position().y() < Look::Get().Px(16))
				held_ = event->position().toPoint();
		}

		void mouseMoveEvent(QMouseEvent* event) override
		{
			if (!held_)
				return;
			const auto global = event->globalPosition().toPoint();
			if (!isWindow())
			{
				if ((event->position().toPoint() - *held_).manhattanLength() < Look::Get().Px(20))
					return;
				const int tall = body_->sizeHint().height();
				setParent(home_->window(), Qt::Tool | Qt::FramelessWindowHint);
				setAttribute(Qt::WA_ShowWithoutActivating);
				resize(width(), tall);
				move(global - *held_);
				show();
				grabMouse();
			}
			move(global - *held_);
		}

		void mouseReleaseEvent(QMouseEvent* event) override
		{
			if (!std::exchange(held_, std::nullopt) || !isWindow())
				return;
			releaseMouse();
			// let go of at either side of the window it goes back there
			const auto at = home_->mapFromGlobal(event->globalPosition().toPoint());
			const int near = Look::Get().Px(30);
			if (!home_->rect().contains(at) || (at.x() > near && at.x() < home_->width() - near))
				return;
			auto* row = static_cast<QHBoxLayout*>(home_->layout());
			setParent(home_, Qt::Widget);
			row->removeWidget(this);
			row->insertWidget(at.x() <= near ? 0 : row->count(), this);
			show();
		}

	private:
		Application& app_;
		QWidget* home_;
		QWidget* body_ = nullptr;
		Mode mode_ = Mode::Object;
		std::optional<QPoint> held_;
		std::vector<std::pair<Button*, std::string>> buttons_;
	};

	/// What the mouse does at the left, what's selected at the right
	class MainWindow::Status : public QWidget
	{
	public:
		Status(QWidget* parent, Application& app) : QWidget(parent), app_(app) { setFixedHeight(Look::Get().Px(26)); }

		QString message;

	protected:
		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(this);
			painter.fillRect(rect(), look(Color::Panel));
			const auto color = look(Color::Label);
			const int size = look.Px(16), top = (height() - size) / 2;
			int end = width() - look.Px(10);
			const auto texts = StatusOf(app_.editor);
			for (auto text = texts.rbegin(); text != texts.rend(); ++text)
			{
				const int wide = std::min(look.TextWidth(Q(*text)) + 1, std::max(0, end - look.Px(10)));
				look.Text(painter, {end - wide, 0, wide, height()}, Q(*text), color);
				end -= wide + look.Px(20);
			}
			int x = look.Px(10);
			if (!message.isEmpty())
			{
				look.Text(painter, {x, 0, std::max(0, end - x), height()}, message, color);
				return;
			}
			const bool edit = app_.editor.mode == Mode::Edit;
			constexpr const char* menus[] = {"Vertex Menu", "Edge Menu", "Face Menu"};
			for (const auto& [icon, text] : {std::pair("mouse_left", "Select"), std::pair("mouse_middle", "Rotate View"),
					 std::pair("mouse_right", edit ? menus[app_.editor.selectMode] : "Object Menu")})
			{
				const int wide = look.TextWidth(text) + 1;
				if (x + size + look.Px(6) + wide > end)
					return;
				look.Icon(painter, icon, QRect(x, top, size, size), color);
				x += size + look.Px(6);
				look.Text(painter, {x, 0, wide, height()}, text, color);
				x += wide + look.Px(20);
			}
		}

	private:
		Application& app_;
	};

	const std::vector<std::string>& MainWindow::Layouts()
	{
		static const std::vector<std::string> layouts{"Layout", "Modeling", "Texturing", "Terrain", "Roads", "Import"};
		return layouts;
	}

	std::string MainWindow::DefaultLayout(const std::string& layout)
	{
		auto view = [](Shading shading, std::optional<Viewpoint> side = std::nullopt) {
			ViewState state;
			state.shading = shading;
			state.camera.target = {60.0, 0.0, 110.0};
			state.camera.distance = 1100.0;
			state.camera.pitch = 18.0;
			state.camera.yaw = 62.0;
			if (side)
				state.camera.LookFrom(*side);
			return Areas("view", state.Text()).Text();
		};
		const std::string side = " 0.198718 column(0.359408 objects{} 0.640592 properties{2})";
		const auto lit = view(Shading::Lit);
		if (layout == "Modeling")
		{
			const auto wire = [&](Viewpoint from) { return view(Shading::Wireframe, from); };
			return "row(0.801282 column(0.5 row(0.5 " + lit + " 0.5 " + wire(Viewpoint::Top) + ") 0.5 row(0.5 " + wire(Viewpoint::Front) + " 0.5 " + wire(Viewpoint::Right) + "))" + side + ")";
		}
		if (layout == "Texturing")
			return "row(0.801282 row(0.6 " + lit + " 0.4 browser{0 All})" + side + ")";
		if (layout == "Terrain")
			return "row(0.801282 " + lit + side + ")";
		if (layout == "Roads")
			return "row(0.801282 row(0.5 " + view(Shading::Lit, Viewpoint::Top) + " 0.5 " + lit + ")" + side + ")";
		if (layout == "Import")
			return "row(0.801282 " + view(Shading::Lit, Viewpoint::Top) + side + ")";
		return "row(0.801282 column(0.733615 " + lit + " 0.266385 browser{0 In This Map})" + side + ")";
	}

	MainWindow::MainWindow(Application& app) : app_(app)
	{
		layout_ = app.store.Get("layout", "Layout");
		if (std::ranges::find(Layouts(), layout_) == Layouts().end())
			layout_ = "Layout";
		Make();
	}

	void MainWindow::Make()
	{
		const auto& look = Look::Get();
		setMinimumSize(look.Px(640), look.Px(400));
		auto* all = new QVBoxLayout(this);
		all->setContentsMargins(0, 0, 0, 0);
		all->setSpacing(0);

		auto* top = new QWidget(this);
		top->setFixedHeight(look.Px(32));
		auto palette = top->palette();
		palette.setColor(QPalette::Window, look(Color::Panel));
		top->setPalette(palette);
		top->setAutoFillBackground(true);
		auto* row = new QHBoxLayout(top);
		row->setContentsMargins(look.Px(11), 0, look.Px(8), 0);
		row->setSpacing(look.Px(6));
		for (const auto& item : WindowMenus())
		{
			auto* button = new Button(top, {}, Q(item.text), false, Button::Style::Menu);
			button->menu = [this, items = item.items](QMenu& menu) { FillMenu(menu, app_, items); };
			row->addWidget(button);
		}
		row->addSpacing(look.Px(13));
		tabs_ = new Tabs(top, *this);
		row->addWidget(tabs_);
		row->addStretch(1);
		auto* play = new Button(top, "play", "Play");
		play->clicked = [this] { app_.Run("map.play"); };
		SetTip(*play, "Play", KeyTextOf(app_, "map.play"));
		play->setEnabled(app_.editor.commands.CanRun("map.play"));
		row->addWidget(play);
		auto* how = new Button(top, "down");
		how->setEnabled(play->isEnabled());
		row->setSpacing(look.Px(6));
		row->addSpacing(-look.Px(2));
		row->addWidget(how);
		all->addWidget(top);

		bar_ = new Bar(this, app_);
		all->addWidget(bar_);
		all->addSpacing(Areas::Gap);

		auto* middle = new QWidget(this);
		auto* across = new QHBoxLayout(middle);
		across->setContentsMargins(0, 0, 0, 0);
		across->setSpacing(Areas::Gap);
		tools_ = new Tools(middle, app_);
		across->addWidget(tools_);
		auto areas = Areas::Parse(app_.store.Get("areas." + layout_, DefaultLayout(layout_)));
		if (!areas)
			areas = Areas::Parse(DefaultLayout(layout_));
		host_ = new AreaHost(middle, app_, std::move(*areas), false);
		across->addWidget(host_, 1);
		tools_->setVisible(app_.store.Is("tools", true));
		all->addWidget(middle, 1);
		all->addSpacing(Areas::Gap);
		status_ = new Status(this, app_);
		all->addWidget(status_);
	}

	void MainWindow::Keep()
	{
		app_.store.Set("layout", layout_);
		app_.store.Set("areas." + layout_, host_->Text());
	}

	void MainWindow::SetLayout(const std::string& layout)
	{
		if (layout == layout_)
			return;
		Keep();
		layout_ = layout;
		auto areas = Areas::Parse(app_.store.Get("areas." + layout_, DefaultLayout(layout_)));
		host_->Set(areas ? std::move(*areas) : std::move(*Areas::Parse(DefaultLayout(layout_))));
		tabs_->update();
	}

	void MainWindow::Again()
	{
		Keep();
		// a pulled out tool panel is a window of its own
		tools_->deleteLater();
		tools_->hide();
		const auto old = findChildren<QWidget*>(Qt::FindDirectChildrenOnly);
		delete host_;
		delete layout();
		for (auto* widget : old)
		{
			widget->hide();
			widget->deleteLater();
		}
		Make();
		for (auto* widget : findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
		{
			if (!old.contains(widget))
				widget->show();
		}
	}

	void MainWindow::Tell(Editor::What)
	{
		bar_->Update();
		tools_->Update();
		status_->message.clear();
		status_->update();
		setWindowTitle((app_.editor.Changed() ? "* " : "") + Q(app_.editor.Name()));
	}

	void MainWindow::ShowMessage(const QString& text)
	{
		status_->message = text;
		status_->update();
	}

	void MainWindow::ToggleTools()
	{
		const bool shown = tools_->isHidden();
		app_.store.Set("tools", shown ? "1" : "0");
		tools_->setVisible(shown);
	}

	void MainWindow::paintEvent(QPaintEvent*)
	{
		QPainter(this).fillRect(rect(), Look::Get()(Color::Window));
	}

	void MainWindow::closeEvent(QCloseEvent* event)
	{
		if (closing_)
			return event->accept();
		event->ignore();
		app_.AskToSave([this] {
			closing_ = true;
			app_.SavePreferences();
			QCoreApplication::quit();
		});
	}

	PanelWindow::PanelWindow(Application& app, Areas areas)
	{
		setAttribute(Qt::WA_DeleteOnClose);
		setMinimumSize(Look::Get().Px(200), Look::Get().Px(120));
		const auto* kind = KindOf(areas.Find(areas.Place({0, 0, 1, 1}).front().id)->kind);
		setWindowTitle(kind ? kind->name : "");
		host_ = new AreaHost(this, app, std::move(areas), true);
	}

	void PanelWindow::resizeEvent(QResizeEvent*)
	{
		host_->setGeometry(rect());
	}
}
