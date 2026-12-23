#include "editor_qt/panel.h"

#include "editor_qt/area_host.h"
#include "editor_qt/browser_panel.h"
#include "editor_qt/logic/menus.h"
#include "editor_qt/look.h"
#include "editor_qt/object_panel.h"
#include "editor_qt/properties_panel.h"
#include "editor_qt/view_panel.h"
#include "editor_qt/widgets.h"

#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>

namespace gmx::editor
{
	namespace
	{
		template <class T>
		Panel* Make(Application& app, AreaHost& host, int area, const std::string& state)
		{
			return new T(app, host, area, state);
		}

		class CheckFilter : public QObject
		{
		public:
			using QObject::QObject;

			bool eventFilter(QObject* watched, QEvent* event) override
			{
				if (event->type() != QEvent::MouseButtonRelease)
					return false;
				auto* action = static_cast<QMenu*>(watched)->actionAt(static_cast<QMouseEvent*>(event)->position().toPoint());
				if (!action || !action->isCheckable() || !action->isEnabled())
					return false;
				action->trigger();
				return true;
			}
		};
	}

	const std::vector<PanelKind>& PanelKinds()
	{
		static const std::vector<PanelKind> kinds{
			{"view", "3D Viewport", "view", Make<ViewPanel>},
			{"objects", "Outliner", "layers", Make<ObjectPanel>},
			{"properties", "Properties", "wrench", Make<PropertiesPanel>},
			{"browser", "Asset Browser", "material", Make<BrowserPanel>},
		};
		return kinds;
	}

	const PanelKind* KindOf(std::string_view kind)
	{
		for (const auto& each : PanelKinds())
		{
			if (kind == each.kind)
				return &each;
		}
		return nullptr;
	}

	Panel::Panel(Application& app, AreaHost& host, int area) : QWidget(&host), app(app), host(host), area(area)
	{
		setFocusPolicy(Qt::ClickFocus);
	}

	Panel::~Panel()
	{
		if (app.Current() == this)
			app.SetCurrent(nullptr);
	}

	std::vector<std::string_view> Panel::Places() const
	{
		return {"Window"};
	}

	void Panel::enterEvent(QEnterEvent*)
	{
		app.SetCurrent(this);
	}

	void Panel::OpenAreaMenu(const QPoint& global)
	{
		app.SetCurrent(this);
		QMenu menu(this);
		FillMenu(menu, app, AreaMenu());
		menu.exec(global);
	}

	Button* Panel::KindButton(QWidget* parent)
	{
		const auto* own = KindOf(host.All().Find(area)->kind);
		auto* button = new Button(parent, own->icon, {}, true);
		SetTip(*button, own->name);
		button->menu = [this, own](QMenu& menu) {
			for (const auto& kind : PanelKinds())
			{
				auto* action = menu.addAction(Look::Get().IconOf(kind.icon), kind.name);
				if (&kind == own)
					menu.setActiveAction(action);
				QObject::connect(action, &QAction::triggered, this, [this, to = kind.kind] {
					// this goes with it
					QMetaObject::invokeMethod(&host, [&host = host, area = area, to] { host.SetKind(area, to); }, Qt::QueuedConnection);
				});
			}
		};
		return button;
	}

	HeaderStrip::HeaderStrip(QWidget* parent) : QWidget(parent)
	{
		const auto& look = Look::Get();
		setFixedHeight(look.Px(32));
		auto* layout = new QHBoxLayout(this);
		layout->setContentsMargins(look.Px(6), 0, look.Px(6), 0);
		layout->setSpacing(look.Px(6));
	}

	void HeaderStrip::Add(QWidget* widget, int stretch)
	{
		static_cast<QHBoxLayout*>(layout())->addWidget(widget, stretch);
	}

	void HeaderStrip::paintEvent(QPaintEvent*)
	{
		QPainter(this).fillRect(rect(), Look::Get()(Color::Header));
	}

	void HeaderStrip::contextMenuEvent(QContextMenuEvent* event)
	{
		static_cast<Panel*>(parentWidget())->OpenAreaMenu(event->globalPos());
	}

	QAction* AddCheck(QMenu& menu, const QString& text, bool on)
	{
		auto* action = menu.addAction(text);
		action->setCheckable(true);
		QObject::connect(action, &QAction::toggled, action, [action](bool to) { action->setIcon(to ? Look::Get().IconOf("check") : QIcon()); });
		action->setChecked(on);
		return action;
	}

	void StayOpen(QMenu& menu)
	{
		menu.installEventFilter(new CheckFilter(&menu));
	}

	QString KeyTextOf(const Application& app, std::string_view command)
	{
		const auto& keys = app.editor.keymap.Of(command);
		return keys.empty() ? QString() : Q(keys.front().Text());
	}

	void FillMenu(QMenu& menu, Application& app, const Menu& items)
	{
		for (const auto& item : items)
		{
			if (item.IsLine())
				menu.addSeparator();
			else if (item.run)
				QObject::connect(menu.addAction(Q(item.text).replace('&', "&&")), &QAction::triggered, &app, item.run, Qt::QueuedConnection);
			else if (item.command.empty())
			{
				auto* inside = menu.addMenu(Q(item.text));
				inside->setEnabled(!item.items.empty());
				FillMenu(*inside, app, item.items);
			}
			else if (const auto* command = app.editor.commands.Find(item.command))
			{
				auto text = Q(command->text).replace('&', "&&");
				if (const auto key = KeyTextOf(app, item.command); !key.isEmpty())
					text += "\t" + key;
				auto* action = command->isOn ? AddCheck(menu, text, app.editor.commands.IsOn(item.command)) : menu.addAction(text);
				if (!command->icon.empty() && !command->isOn)
					action->setIcon(Look::Get().IconOf(Q(command->icon)));
				action->setEnabled(app.editor.commands.CanRun(item.command));
				QObject::connect(action, &QAction::triggered, &app, [&app, id = item.command] { app.Run(id); }, Qt::QueuedConnection);
			}
		}
	}

	Button* CommandButton(QWidget* parent, Application& app, const std::string& command, bool flat)
	{
		const auto* found = app.editor.commands.Find(command);
		auto* button = new Button(parent, Q(found->icon), {}, false, flat ? Button::Style::Flat : Button::Style::Boxed);
		button->clicked = [&app, command] { app.Run(command); };
		// not one that isn't made yet
		button->setEnabled(found->run != nullptr);
		SetTip(*button, Q(found->text), [&app, command] {
			const auto keys = KeyTextOf(app, command);
			return keys.isEmpty() ? KeyTextOf(app, CommandOf(command)) : keys;
		});
		return button;
	}
}
