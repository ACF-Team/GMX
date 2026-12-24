#include "editor_qt/properties_panel.h"

#include "editor_qt/logic/numbers.h"
#include "editor_qt/look.h"
#include "editor_qt/property_view.h"
#include "editor_qt/widgets.h"

#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

namespace gmx::editor
{
	class PropertiesPanel::Tabs : public QWidget
	{
	public:
		explicit Tabs(PropertiesPanel& panel) : QWidget(&panel), panel_(panel)
		{
			setFixedWidth(Look::Get().Px(34));
			setMouseTracking(true);
		}

		void Set(std::vector<TabInfo> tabs, Tab on)
		{
			tabs_ = std::move(tabs);
			on_ = on;
			update();
		}

	protected:
		QRect Place(int i) const { return {0, Look::Get().Px(4 + i * 32), width(), Look::Get().Px(32)}; }

		int At(const QPointF& at) const
		{
			for (int i = 0; i < static_cast<int>(tabs_.size()); ++i)
			{
				if (Place(i).contains(at.toPoint()))
					return i;
			}
			return -1;
		}

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(this);
			painter.fillRect(rect(), look(Color::Tabs));
			for (int i = 0; i < static_cast<int>(tabs_.size()); ++i)
			{
				const auto& tab = tabs_[static_cast<std::size_t>(i)];
				const auto place = Place(i);
				if (tab.tab == on_)
					painter.fillRect(place, look(Color::Panel));
				const int size = look.Px(18);
				look.Icon(painter, tab.icon, QRect(place.x() + (place.width() - size) / 2, place.y() + (place.height() - size) / 2, size, size),
					look(tab.tab == on_ || i == over_ ? Color::Text : Color::TabText));
			}
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			HideTip();
			if (const int i = At(event->position()); i >= 0 && event->button() == Qt::LeftButton)
				panel_.Pick(tabs_[static_cast<std::size_t>(i)].tab);
		}

		void mouseMoveEvent(QMouseEvent* event) override
		{
			const int i = At(event->position());
			if (i == over_)
				return;
			over_ = i;
			update();
			if (i < 0)
				HideTip();
			else
				ShowTip({mapToGlobal(Place(i).topLeft()), Place(i).size()}, tabs_[static_cast<std::size_t>(i)].name, {}, TipPlace::Beside);
		}

		void leaveEvent(QEvent*) override
		{
			over_ = -1;
			HideTip();
			update();
		}

	private:
		PropertiesPanel& panel_;
		std::vector<TabInfo> tabs_;
		Tab on_ = Tab::Object;
		int over_ = -1;
	};

	class PropertiesPanel::Title : public QWidget
	{
	public:
		explicit Title(QWidget* parent) : QWidget(parent) { setFixedHeight(Look::Get().Px(28)); }

		void Set(const QString& icon, const QString& name)
		{
			icon_ = icon;
			name_ = name;
			update();
		}

	protected:
		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(this);
			const int size = look.Px(16);
			if (name_.isEmpty())
				return;
			look.Icon(painter, icon_, QRect(0, look.Px(4), size, size), look(icon_ == "folder" ? Color::Folder : Color::Text));
			look.Text(painter, {look.Px(22), 0, width() - look.Px(22), look.Px(24)}, name_, look(Color::Text), Qt::AlignLeft, true);
		}

	private:
		QString icon_;
		QString name_;
	};

	PropertiesPanel::PropertiesPanel(Application& app, AreaHost& host, int area, const std::string& state) : Panel(app, host, area)
	{
		if (const auto tab = ParseNumber(state); tab && *tab >= 0.0 && *tab <= static_cast<double>(Tab::Terrain))
			tab_ = static_cast<Tab>(static_cast<int>(*tab));
		const auto& look = Look::Get();
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		auto* header = new HeaderStrip(this);
		header->Add(KindButton(header));
		search_ = new SearchField(header);
		header->Add(search_, 1);
		QObject::connect(search_, &QLineEdit::textChanged, this, [this] { Fill(); });
		layout->addWidget(header);

		auto* row = new QHBoxLayout;
		row->setSpacing(0);
		tabs_ = new Tabs(*this);
		row->addWidget(tabs_);
		scroll_ = new QScrollArea(this);
		scroll_->setFrameShape(QFrame::NoFrame);
		scroll_->setWidgetResizable(true);
		scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		scroll_->setMinimumSize(0, 0);
		auto* body = new QWidget;
		auto* inside = new QVBoxLayout(body);
		inside->setContentsMargins(look.Px(10), look.Px(8), look.Px(10), look.Px(8));
		inside->setSpacing(0);
		title_ = new Title(body);
		inside->addWidget(title_);
		view_ = new PropertyView(body, true, 118);
		view_->picked = [this](const QRect& at) {
			// once the scroll area knows how tall it is
			QMetaObject::invokeMethod(this, [this, at] {
				const int top = view_->y() + at.top();
				scroll_->ensureVisible(0, top + at.height() - 1, 0, Look::Get().Px(8));
				scroll_->ensureVisible(0, top, 0, Look::Get().Px(8));
			}, Qt::QueuedConnection);
		};
		inside->addWidget(view_);
		inside->addStretch(1);
		scroll_->setWidget(body);
		// as wide as there's room, whatever's in it
		body->setMinimumWidth(1);
		auto palette = scroll_->palette();
		palette.setColor(QPalette::Window, look(Color::Panel));
		scroll_->setPalette(palette);
		body->setAutoFillBackground(true);
		row->addWidget(scroll_, 1);
		layout->addLayout(row, 1);
		Fill();
	}

	std::string PropertiesPanel::State() const
	{
		return NumberText(static_cast<int>(tab_));
	}

	void PropertiesPanel::Pick(Tab tab)
	{
		tab_ = tab;
		Fill();
	}

	void PropertiesPanel::Fill()
	{
		auto tabs = TabsFor(app.editor);
		auto shown = tab_;
		if (std::ranges::find(tabs, shown, &TabInfo::tab) == tabs.end())
			shown = Tab::Object;
		tabs_->setVisible(!tabs.empty());
		tabs_->Set(std::move(tabs), shown);
		auto page = PageFor(app.editor, shown);
		title_->Set(Q(page.icon), Q(page.title));
		const auto search = search_->text().toStdString();
		view_->Show(search.empty() ? std::move(page.top) : std::vector<PropertyRow>(), Search(std::move(page.panels), search));
	}

	void PropertiesPanel::Tell(Editor::What what)
	{
		if (what == Editor::What::Pictures)
		{
			for (auto* each : findChildren<QWidget*>())
				each->update();
		}
		else if (what != Editor::What::View && what != Editor::What::Rows)
			Fill();
	}
}
