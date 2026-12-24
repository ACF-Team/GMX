#include "editor_qt/browser_panel.h"

#include "editor_qt/browser.h"
#include "editor_qt/look.h"
#include "editor_qt/widgets.h"

#include <QHBoxLayout>
#include <QMenu>
#include <QVBoxLayout>

namespace gmx::editor
{
	BrowserPanel::BrowserPanel(Application& app, AreaHost& host, int area, const std::string& state) : Panel(app, host, area)
	{
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		auto* header = new HeaderStrip(this);
		header->Add(KindButton(header));
		row_ = new QWidget(header);
		auto* joined = new QHBoxLayout(row_);
		joined->setContentsMargins(0, 0, 0, 0);
		joined->setSpacing(0);
		for (int i = 0; i < 4; ++i)
		{
			auto* button = new Button(row_, {}, Q(app.editor.libraries[static_cast<std::size_t>(i)].name));
			if (i > 0)
				button->JoinLeft();
			button->clicked = [this, i] { Pick(static_cast<std::size_t>(i)); };
			joined->addWidget(button);
			buttons_.push_back(button);
		}
		header->Add(row_);
		list_ = new Button(header, {}, "-", true);
		list_->menu = [this](QMenu& menu) {
			for (int i = 0; i < 4; ++i)
			{
				auto* action = menu.addAction(Q(this->app.editor.libraries[static_cast<std::size_t>(i)].name));
				if (static_cast<std::size_t>(i) == browser_->Library())
					menu.setActiveAction(action);
				QObject::connect(action, &QAction::triggered, this, [this, i] { Pick(static_cast<std::size_t>(i)); });
			}
		};
		header->Add(list_);
		static_cast<QHBoxLayout*>(header->layout())->addStretch(1);
		search_ = new SearchField(header);
		search_->setMinimumWidth(Look::Get().Px(60));
		search_->setMaximumWidth(Look::Get().Px(230));
		header->Add(search_, 1000);
		filter_ = new Button(header, "filter", {}, true);
		SetTip(*filter_, "Filter");
		filter_->menu = [this](QMenu& menu) {
			for (auto* which : {&browser_->inMap, &browser_->favorite})
			{
				QObject::connect(AddCheck(menu, which == &browser_->inMap ? "In This Map" : "Favorites", *which), &QAction::triggered, this, [this, which](bool on) {
					*which = on;
					filter_->SetOn(browser_->inMap || browser_->favorite);
					browser_->Fill();
				});
			}
			StayOpen(menu);
		};
		header->Add(filter_);
		QObject::connect(search_, &QLineEdit::textChanged, this, [this](const QString& text) { browser_->Search(text.toStdString()); });
		layout->addWidget(header);
		browser_ = new Browser(app, this);
		browser_->Read(state);
		layout->addWidget(browser_, 1);
		Pick(browser_->Library());
	}

	std::string BrowserPanel::State() const
	{
		return browser_->State();
	}

	void BrowserPanel::resizeEvent(QResizeEvent*)
	{
		Fit();
	}

	void BrowserPanel::Fit()
	{
		const auto& look = Look::Get();
		// the kind, the filter and a search that can still be read
		const bool roomy = width() >= row_->sizeHint().width() + look.Px(54 + 54 + 90 + 6 * 5);
		row_->setVisible(roomy);
		list_->setVisible(!roomy);
	}

	void BrowserPanel::Pick(std::size_t library)
	{
		for (std::size_t i = 0; i < buttons_.size(); ++i)
			buttons_[i]->SetOn(i == library);
		list_->SetText(Q(app.editor.libraries[library].name));
		browser_->Show(library);
	}

	void BrowserPanel::Tell(Editor::What what)
	{
		browser_->Tell(what);
	}
}
