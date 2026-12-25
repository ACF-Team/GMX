#include "editor_qt/windows.h"

#include "editor_qt/area_host.h"
#include "editor_qt/drag.h"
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
#include <QScreen>
#include <QTimer>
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

		/// "10 20 1600 900", with " max" for one that's maximized
		std::string PlaceOf(const QWidget& window)
		{
			const auto at = window.isMaximized() || window.isFullScreen() ? window.normalGeometry() : window.geometry();
			return QString("%1 %2 %3 %4%5").arg(at.x()).arg(at.y()).arg(at.width()).arg(at.height()).arg(window.isMaximized() ? " max" : "").toStdString();
		}

		void PutAt(QWidget& window, const std::string& place)
		{
			const auto parts = Q(place).split(' ');
			if (parts.size() < 4)
				return;
			const auto number = [&](qsizetype i) { return std::clamp(parts[i].toInt(), -100000, 100000); };
			window.setGeometry(OnScreen({number(0), number(1), std::max(1, number(2)), std::max(1, number(3))}));
			if (parts.value(4) == "max")
				window.setWindowState(Qt::WindowMaximized);
		}
	}

	QRect OnScreen(QRect at)
	{
		const auto all = QGuiApplication::screens();
		// enough of its top to get hold of
		const QRect top(at.x(), at.y(), at.width(), 24);
		const auto reached = [&](const QScreen* screen) { const auto part = screen->availableGeometry().intersected(top); return part.width() >= std::min(40, at.width()) && part.height() >= 12; };
		if (std::ranges::none_of(all, reached))
		{
			const auto screen = QGuiApplication::primaryScreen()->availableGeometry();
			at.setSize(at.size().boundedTo(screen.size()));
			at.moveCenter(screen.center());
		}
		return at;
	}

	/// The names of the layouts, or only the current one with a list when there's no room
	class MainWindow::Tabs : public QWidget
	{
	public:
		Tabs(QWidget* parent, MainWindow& window) : QWidget(parent), window_(window)
		{
			setFixedHeight(Look::Get().Px(32));
			setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
			setMouseTracking(true);
			Update();
		}

		void Update()
		{
			setMinimumWidth(WidthOf(window_.Layout()) + Arrow());
			update();
		}

		QSize sizeHint() const override
		{
			int width = 0;
			for (const auto& layout : Layouts())
				width += WidthOf(layout);
			return {width, Look::Get().Px(32)};
		}

	protected:
		static int WidthOf(const std::string& layout) { return Look::Get().TextWidth(Q(layout)) + Look::Get().Px(28); }
		static int Arrow() { return Look::Get().Px(20); }
		bool Short() const { return width() < sizeHint().width(); }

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
			if (Short())
			{
				const QRect place(0, look.Px(4), minimumWidth(), look.Px(28));
				painter.fillRect(place, look(Color::Window));
				look.Text(painter, place.adjusted(look.Px(14), 0, -Arrow(), 0), Q(window_.Layout()), look(Color::Text));
				look.Icon(painter, "down", QRect(place.right() + 1 - look.Px(24), place.y() + look.Px(6), look.Px(16), look.Px(16)), look(Color::Text));
				return;
			}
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
			if (event->button() != Qt::LeftButton)
				return;
			if (Short())
			{
				std::vector<Choice> layouts;
				for (const auto& layout : Layouts())
					layouts.push_back({layout, layout});
				ChooseFrom(*this, layouts, window_.Layout(), [this](const std::string& to) { window_.SetLayout(to); });
			}
			else if (const int i = At(event->position().x()); i >= 0)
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
				auto& part = parts_.emplace_back();
				for (const auto& command : group)
				{
					auto* button = CommandButton(this, app, command, true);
					part.push_back(button);
					buttons_.emplace_back(button, command);
					button->clicked = [&app, command] { app.Run(InMode(command, app.editor.mode)); };
					if (command == "grid.smaller")
						part.push_back(MakeGrid());
				}
				part.push_back(new Divider(this, false));
				for (auto* widget : part)
					layout->addWidget(widget);
			}
			label_ = new Label(this);
			slider_ = new Slider(this, Editor::MinSpeed, Editor::MaxSpeed);
			slider_->changed = [&app](double to) { app.editor.SetSpeed(to); };
			speed_ = new NumberField(this, Speed());
			speed_->setFixedWidth(look.Px(64));
			SetTip(*slider_, "Movement Speed");
			SetTip(*speed_, "Movement Speed");
			layout->addSpacing(look.Px(4));
			for (auto* widget : std::initializer_list<QWidget*>{label_, slider_, speed_})
			{
				layout->addWidget(widget);
				layout->addSpacing(look.Px(4));
			}
			layout->addStretch(1);
			Update();
		}

		void Update()
		{
			for (const auto& [button, command] : buttons_)
			{
				const auto id = InMode(command, app_.editor.mode);
				button->setEnabled(app_.editor.commands.CanRun(id));
				button->SetOn(app_.editor.commands.IsOn(id));
			}
			grid_->text = Q(NumberText(app_.editor.grid));
			grid_->update();
			slider_->Set(app_.editor.speed);
			speed_->Set(Speed());
		}

	protected:
		/// What's in menus too goes first when there's no room
		void Fit()
		{
			const auto& look = Look::Get();
			std::vector<std::vector<QWidget*>> order{{slider_}, {label_}, parts_[2], parts_[3], parts_[4], parts_[0], parts_[1]};
			int width = look.Px(6 + 6 + 4 + 4 * 3);
			const auto widthOf = [&](const std::vector<QWidget*>& widgets) {
				int all = 0;
				for (const auto* widget : widgets)
					all += std::max(widget->minimumWidth(), widget->sizeHint().width()) + look.Px(2);
				return all;
			};
			width += widthOf({slider_, label_, speed_});
			for (const auto& part : parts_)
				width += widthOf(part);
			for (const auto& part : order)
			{
				const bool shown = width <= this->width();
				width -= shown ? 0 : widthOf(part);
				for (auto* widget : part)
					widget->setVisible(shown);
			}
		}

		void resizeEvent(QResizeEvent*) override { Fit(); }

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
			GridBox(QWidget* parent, Application& app) : QWidget(parent), app_(app)
			{
				// the longest one, 0.125 or 16384
				setFixedSize(Look::Get().TextWidth("00000") + Look::Get().Px(9 + 26), Look::Get().Px(24));
			}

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
		std::vector<std::vector<QWidget*>> parts_;
		GridBox* grid_ = nullptr;
		Label* label_;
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
			Make();
		}

		/// "left", "right", or how far from the window's corner it is when it's pulled off
		std::string Place() const
		{
			if (!isWindow())
				return home_->layout()->indexOf(this) == 0 ? "left" : "right";
			const auto at = pos() - home_->window()->geometry().topLeft();
			return std::to_string(at.x()) + " " + std::to_string(at.y());
		}

		void Put(const std::string& place)
		{
			const auto parts = Q(place).split(' ');
			auto* row = static_cast<QHBoxLayout*>(home_->layout());
			const bool shown = !isHidden();
			row->removeWidget(this);
			if (parts.size() == 2)
			{
				PullOff();
				move(OnScreen({home_->window()->geometry().topLeft() + QPoint(parts[0].toInt(), parts[1].toInt()), size()}).topLeft());
			}
			else
			{
				if (isWindow())
					setParent(home_, Qt::Widget);
				row->insertWidget(place == "right" ? row->count() : 0, this);
			}
			setVisible(shown);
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
			for (auto* child : findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
			{
				child->hide();
				child->deleteLater();
			}
			buttons_.clear();
			groups_.clear();
			dividers_.clear();
			mode_ = app_.editor.mode;
			for (const auto& group : gmx::editor::Tools(mode_, SculptedGround(app_.editor) != nullptr))
			{
				if (!groups_.empty())
					dividers_.push_back(new Divider(this, true));
				auto& made = groups_.emplace_back();
				for (const auto& tool : group)
				{
					auto* button = CommandButton(this, app_, tool, true);
					button->SetIconSize(20);
					SetTip(*button, Q(app_.editor.commands.Find(tool)->text), [&app = app_, tool] { return KeyTextOf(app, tool); }, TipPlace::Beside);
					made.push_back(button);
					buttons_.emplace_back(button, tool);
				}
			}
			for (auto* divider : dividers_)
				divider->show();
			for (const auto& [button, command] : buttons_)
			{
				button->SetOn(app_.editor.commands.IsOn(command));
				button->show();
			}
			if (isWindow())
				resize(width(), TallWith(1));
			Arrange();
		}

		int TallWith(int columns) const
		{
			const auto& look = Look::Get();
			int tall = look.Px(18 + 3);
			for (const auto& group : groups_)
				tall += (static_cast<int>(group.size()) + columns - 1) / columns * look.Px(34);
			for (const auto* divider : dividers_)
				tall += divider->height();
			return tall;
		}

		/// As many beside each other as it takes for all to fit
		void Arrange()
		{
			const auto& look = Look::Get();
			int columns = 1;
			while (columns < 4 && !isWindow() && TallWith(columns) > height())
				++columns;
			const int size = look.Px(34), edge = look.Px(3);
			setFixedWidth(edge * 2 + size * columns);
			int y = look.Px(18);
			for (std::size_t i = 0; i < groups_.size(); ++i)
			{
				if (i > 0)
				{
					dividers_[i - 1]->setGeometry(edge, y, width() - edge * 2, dividers_[i - 1]->height());
					y += dividers_[i - 1]->height();
				}
				for (int j = 0; j < static_cast<int>(groups_[i].size()); ++j)
					groups_[i][static_cast<std::size_t>(j)]->setGeometry(edge + j % columns * size, y + j / columns * size, size, size);
				y += (static_cast<int>(groups_[i].size()) + columns - 1) / columns * size;
			}
		}

		void resizeEvent(QResizeEvent*) override { Arrange(); }

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(this);
			painter.fillRect(rect(), look(Color::Panel));
			for (int x = look.Px(10); x < width() - look.Px(8); x += look.Px(5))
				painter.fillRect(x, look.Px(5), look.Px(2), look.Px(2), look(Color::Check));
			if (isWindow())
			{
				painter.setPen(look(Color::Line));
				painter.drawRect(rect().adjusted(0, 0, -1, -1));
			}
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			if (event->button() != Qt::LeftButton || event->position().y() >= Look::Get().Px(16))
				return;
			held_ = event->position().toPoint();
			from_ = Place();
			MouseDrag::Begin(*this, Qt::LeftButton, [this] {
				held_.reset();
				if (isWindow())
					releaseMouse();
				Put(from_);
			});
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
				PullOff();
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
			Put(at.x() <= near ? "left" : "right");
			show();
		}

		void PullOff()
		{
			setParent(home_->window(), Qt::Tool | Qt::FramelessWindowHint);
			setAttribute(Qt::WA_ShowWithoutActivating);
			resize(width(), TallWith(1));
			Arrange();
		}

	private:
		Application& app_;
		QWidget* home_;
		std::vector<std::vector<Button*>> groups_;
		std::vector<Divider*> dividers_;
		Mode mode_ = Mode::Object;
		std::optional<QPoint> held_;
		/// Where it was when it was taken hold of
		std::string from_;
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
			if (const auto doing = app_.Doing(); !doing.isEmpty() || !message.isEmpty())
			{
				look.Text(painter, {x, 0, std::max(0, end - x), height()}, doing.isEmpty() ? message : doing, color);
				return;
			}
			const auto widthOf = [&](const QString& key) { return std::max(look.Px(20), look.TextWidth(key) + look.Px(12)); };
			auto say = [&](const QString& text) {
				const int wide = look.TextWidth(text) + 1;
				look.Text(painter, {x, 0, wide, height()}, text, color);
				x += wide + look.Px(20);
			};
			auto box = [&](const QString& key) {
				const QRect place(x, (height() - look.Px(20)) / 2, widthOf(key), look.Px(20));
				painter.fillRect(place, look(Color::Line));
				painter.fillRect(place.adjusted(1, 1, -1, -1), look(Color::Field));
				look.Text(painter, place, key, look(Color::Text), Qt::AlignHCenter);
				x += place.width() + look.Px(6);
			};
			// a key and what it does. False when there's no room
			auto keyed = [&](const QString& key, const QString& text) {
				if (x + widthOf(key) + look.Px(6) + look.TextWidth(text) + 1 > end)
					return false;
				box(key);
				say(text);
				return true;
			};
			if (const auto* running = app_.editor.Running())
			{
				for (const auto& hint : running->Hints())
				{
					if (!hint.icon.empty())
					{
						look.Icon(painter, Q(hint.icon), QRect(x, top, size, size), color);
						x += size + look.Px(6);
					}
					for (const auto& key : Q(hint.keys).split(' ', Qt::SkipEmptyParts))
						box(key);
					say(Q(hint.text));
				}
				return;
			}
			const bool drawn = app_.editor.commands.CanRun("tool.confirm");
			if (drawn)
			{
				for (const auto* command : {"tool.confirm", "tool.cancel"})
				{
					if (const auto key = KeyTextOf(app_, command); !key.isEmpty())
						keyed(key, Q(app_.editor.commands.Find(command)->text));
				}
			}
			const bool edit = app_.editor.mode == Mode::Edit;
			constexpr const char* menus[] = {"Vertex Menu", "Edge Menu", "Face Menu"};
			std::vector<std::pair<const char*, const char*>> does{{"mouse_left", "Select"}, {"mouse_middle", "Rotate View"}, {"mouse_right", edit ? menus[app_.editor.selectMode] : "Object Menu"}};
			const auto mouse = MouseOf(app_.editor.tool);
			if (!mouse.left.empty())
				does[0].second = mouse.left.c_str();
			if (!mouse.right.empty())
				does[2].second = mouse.right.c_str();
			if (!mouse.key.empty())
				does.emplace_back(mouse.key.c_str(), mouse.with.c_str());
			if (app_.editor.mode == Mode::Sculpt)
				does = {{"mouse_left", "Sculpt"}, {"mouse_middle", "Rotate View"}, {"Ctrl", "Subtract"}, {"Shift", "Smooth"}};
			if (const auto tool = SculptedGround(app_.editor) ? GroundToolOf(app_.editor.tool) : std::nullopt)
			{
				does[0].second = tool == GroundTool::Paint ? "Paint" : "Sculpt";
				does[2].second = tool == GroundTool::Paint || tool == GroundTool::Holes ? "Erase" : "Subtract";
				if (tool == GroundTool::Holes)
					does.pop_back();
			}
			for (const auto& [icon, text] : does)
			{
				if (drawn && icon != std::string_view("mouse_middle"))
					continue;
				if (QChar(icon[0]).isUpper())
				{
					if (!keyed(icon, text))
						return;
					continue;
				}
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
		const std::string side = " 0.198718 column(0.359408 objects{} 0.640592 properties{1})";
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
		resize(1600, 900);
		PutAt(*this, app.store.Get("window"));
		Make();
	}

	void MainWindow::Make()
	{
		const auto& look = Look::Get();
		// never more than the screen, a big scale has to be got out of again
		setMinimumSize(QSize(look.Px(640), look.Px(400)).boundedTo(screen()->availableSize() * 0.9));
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
		const auto menus = WindowMenus(app_.editor);
		for (std::size_t i = 0; i < menus.size(); ++i)
		{
			auto* button = new Button(top, {}, Q(menus[i].text), false, Button::Style::Menu);
			button->menu = [this, i](QMenu& menu) { FillMenu(menu, app_, WindowMenus(app_.editor)[i].items); };
			button->setFixedWidth(button->sizeHint().width());
			row->addWidget(button);
		}
		row->addSpacing(look.Px(13));
		tabs_ = new Tabs(top, *this);
		row->addWidget(tabs_);
		// after the tabs have what they need
		row->addItem(new QSpacerItem(0, 0, QSizePolicy::MinimumExpanding));
		play_ = new Button(top, "play", "Play");
		play_->clicked = [this] { app_.Run("map.play"); };
		SetTip(*play_, "Play", [&app = app_] { return KeyTextOf(app, "map.play"); });
		play_->setEnabled(app_.editor.commands.CanRun("map.play"));
		play_->setFixedWidth(play_->sizeHint().width());
		row->addWidget(play_);
		auto* how = new Button(top, "down");
		how->setEnabled(play_->isEnabled());
		how->menu = [this](QMenu& menu) {
			FillMenu(menu, app_, PlayMenu());
			StayOpen(menu);
		};
		how->setFixedWidth(how->sizeHint().width());
		SetTip(*how, "Play Options");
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
		host_ = new AreaHost(middle, app_, AreasOf(layout_), false);
		across->addWidget(host_, 1);
		tools_->Put(app_.store.Get("tools.place", "left"));
		tools_->setVisible(app_.store.Is("tools", true));
		all->addWidget(middle, 1);
		all->addSpacing(Areas::Gap);
		status_ = new Status(this, app_);
		all->addWidget(status_);
	}

	Areas MainWindow::AreasOf(const std::string& layout) const
	{
		auto areas = Areas::Parse(app_.store.Get("areas." + layout));
		return areas ? std::move(*areas) : std::move(*Areas::Parse(DefaultLayout(layout)));
	}

	void MainWindow::Keep()
	{
		auto& store = app_.store;
		store.Set("layout", layout_);
		store.Set("areas." + layout_, host_->Text());
		store.Set("tools.place", tools_->Place());
		// before that the last run's are still there to be opened
		if (!shown_)
			return;
		store.Set("window", PlaceOf(*this));
		for (const auto& window : store.Under("windows."))
			store.Remove("windows." + window);
		int count = 0;
		for (auto* host : app_.Hosts())
		{
			if (host->PulledOut())
				store.Set("windows." + std::to_string(count++), PlaceOf(*host->window()) + "\n" + host->Text());
		}
	}

	void MainWindow::OpenWindows()
	{
		for (const auto& name : app_.store.Under("windows."))
		{
			const auto text = app_.store.Get("windows." + name);
			const auto line = text.find('\n');
			if (auto areas = line != text.npos ? Areas::Parse(std::string_view(text).substr(line + 1)) : std::nullopt)
				PutAt(*app_.OpenWindow(std::move(*areas), {}).window(), text.substr(0, line));
		}
		if (!app_.background && app_.Hosts().size() > 1)
			activateWindow();
	}

	void MainWindow::showEvent(QShowEvent*)
	{
		if (std::exchange(shown_, true))
			return;
		tools_->setVisible(app_.store.Is("tools", true));
		// in front of this one
		QTimer::singleShot(0, this, [this] { OpenWindows(); });
	}

	void MainWindow::ResetLayout()
	{
		host_->Set(std::move(*Areas::Parse(DefaultLayout(layout_))));
		app_.editor.Tell(Editor::What::View);
	}

	void MainWindow::ForgetCameras()
	{
		for (const auto& layout : Layouts())
		{
			auto areas = Areas::Parse(app_.store.Get("areas." + layout));
			if (layout == layout_ || !areas)
				continue;
			for (const auto& placed : areas->Place({0, 0, 1000, 1000}))
			{
				auto* area = areas->Find(placed.id);
				if (area->kind != "view")
					continue;
				auto view = ViewState::Parse(area->state);
				const Camera fresh;
				view.camera.target = fresh.target;
				view.camera.distance = fresh.distance;
				view.camera.cut.reset();
				area->state = view.Text();
			}
			app_.store.Set("areas." + layout, areas->Text());
		}
	}

	void MainWindow::SetLayout(const std::string& layout)
	{
		if (layout == layout_)
			return;
		Keep();
		layout_ = layout;
		host_->Set(AreasOf(layout_));
		tabs_->Update();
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
			if (!old.contains(widget) && widget != tools_)
				widget->show();
		}
		tools_->setVisible(app_.store.Is("tools", true));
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

	void MainWindow::ShowDoing()
	{
		play_->SetIcon(app_.Playing() ? "close" : "play");
		play_->SetText(app_.Playing() ? "Stop" : "Play");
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
		if (app_.Leaving())
			return event->accept();
		event->ignore();
		app_.Quit();
	}

	PanelWindow::PanelWindow(Application& app, Areas areas)
	{
		setAttribute(Qt::WA_DeleteOnClose);
		setMinimumSize(Look::Get().Px(200), Look::Get().Px(120));
		const auto* kind = KindOf(areas.Find(areas.Place({0, 0, 1, 1}).front().id)->kind);
		setWindowTitle(kind ? kind->name : "");
		host_ = new AreaHost(this, app, std::move(areas), true);
		// or its first field gets the keyboard
		setFocus();
	}

	void PanelWindow::resizeEvent(QResizeEvent*)
	{
		host_->setGeometry(rect());
	}
}
