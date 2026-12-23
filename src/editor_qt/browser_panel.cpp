#include "editor_qt/browser_panel.h"

#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/properties.h"
#include "editor_qt/look.h"
#include "editor_qt/swatch.h"
#include "editor_qt/widgets.h"

#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>

namespace gmx::editor
{
	namespace
	{
		constexpr const char* Everything = "All";
		constexpr const char* InThisMap = "In This Map";
		constexpr const char* Favorites = "Favorites";

		std::string FolderOf(const std::string& item)
		{
			const auto slash = item.find('/');
			return slash != item.npos ? item.substr(0, slash) : std::string();
		}

		/// A material, model, class or sound something in the map has
		std::set<std::string> UsedIn(const Table& objects, int library)
		{
			std::set<std::string> used;
			objects.ForEach([&](const ObjectPtr& object) {
				if (library == 0)
				{
					if (const auto* mesh = std::get_if<MeshPtr>(&object->shape); mesh && *mesh)
						used.insert((*mesh)->materials.begin(), (*mesh)->materials.end());
				}
				else if (library == 1)
				{
					if (const auto* copies = std::get_if<CopiesPtr>(&object->shape); copies && *copies)
						used.insert((*copies)->model);
				}
				else if (object->entity)
				{
					if (library == 2)
						used.insert(object->entity->classname.Str());
					else
					{
						for (const auto& [key, value] : object->entity->settings)
						{
							if (value.Str().ends_with(".wav") || value.Str().ends_with(".mp3"))
								used.insert(value.Str());
						}
					}
				}
			});
			return used;
		}
	}

	class BrowserPanel::Folders : public QAbstractScrollArea
	{
	public:
		explicit Folders(BrowserPanel& panel) : QAbstractScrollArea(&panel), panel_(panel)
		{
			setFrameShape(QFrame::NoFrame);
			setFixedWidth(Look::Get().Px(196));
			setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			setMinimumHeight(0);
		}

		void Set(std::vector<std::string> names)
		{
			names_ = std::move(names);
			Range();
		}

	protected:
		int Row() const { return Look::Get().Px(24); }
		int Top() const { return Look::Get().Px(6); }

		void Range()
		{
			verticalScrollBar()->setRange(0, std::max(0, static_cast<int>(names_.size()) * Row() + 2 * Top() - viewport()->height()));
			verticalScrollBar()->setPageStep(viewport()->height());
			verticalScrollBar()->setSingleStep(Row());
			viewport()->update();
		}

		void resizeEvent(QResizeEvent*) override { Range(); }

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(viewport());
			painter.fillRect(viewport()->rect(), look(Color::Section));
			for (int i = 0; i < static_cast<int>(names_.size()); ++i)
			{
				const QRect row(0, Top() + i * Row() - verticalScrollBar()->value(), viewport()->width(), Row());
				if (!row.intersects(viewport()->rect()))
					continue;
				const auto& name = names_[static_cast<std::size_t>(i)];
				const bool on = name == panel_.folder_;
				if (on)
					painter.fillRect(row, look(Color::Selected));
				const auto color = look(on ? Color::SelectedText : Color::Text);
				const int size = look.Px(16);
				const char* icon = i == 0 ? "view" : i == 1 ? "world" : i == 2 ? "favorite" : "folder";
				look.Icon(painter, icon, QRect(look.Px(10), row.y() + (Row() - size) / 2, size, size), i > 2 && !on ? look(Color::Folder) : color);
				look.Text(painter, row.adjusted(look.Px(32), 0, -look.Px(8), 0), Q(name), color);
			}
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			const int row = (static_cast<int>(event->position().y()) - Top() + verticalScrollBar()->value()) / Row();
			if (event->button() != Qt::LeftButton || row < 0 || row >= static_cast<int>(names_.size()))
				return;
			panel_.folder_ = names_[static_cast<std::size_t>(row)];
			panel_.Fill();
		}

	private:
		BrowserPanel& panel_;
		std::vector<std::string> names_;
	};

	class BrowserPanel::Items : public QAbstractScrollArea
	{
	public:
		explicit Items(BrowserPanel& panel) : QAbstractScrollArea(&panel), panel_(panel)
		{
			setFrameShape(QFrame::NoFrame);
			setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			setMinimumSize(0, 0);
		}

		void Set(std::vector<std::string> items)
		{
			items_ = std::move(items);
			Range();
		}

	protected:
		int Size() const { return Look::Get().Px(112); }
		int Gap() const { return Look::Get().Px(10); }
		int High() const { return Look::Get().Px(143); }
		int Across() const { return std::max(1, (viewport()->width() - Gap()) / (Size() + Gap())); }

		QRect Place(int i) const
		{
			return {Gap() + i % Across() * (Size() + Gap()), Gap() + i / Across() * High() - verticalScrollBar()->value(), Size(), High()};
		}

		void Range()
		{
			const int rows = (static_cast<int>(items_.size()) + Across() - 1) / Across();
			verticalScrollBar()->setRange(0, std::max(0, rows * High() + Gap() - viewport()->height()));
			verticalScrollBar()->setPageStep(viewport()->height());
			verticalScrollBar()->setSingleStep(High() / 3);
			viewport()->update();
		}

		void resizeEvent(QResizeEvent*) override { Range(); }

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(viewport());
			painter.fillRect(viewport()->rect(), look(Color::Panel));
			const int first = std::max(0, (verticalScrollBar()->value() - Gap()) / High()) * Across();
			const int end = std::min(static_cast<int>(items_.size()), first + (viewport()->height() / High() + 2) * Across());
			for (int i = first; i < end; ++i)
			{
				const auto place = Place(i);
				const auto& item = items_[static_cast<std::size_t>(i)];
				const QRect picture(place.topLeft(), QSize(Size(), Size()));
				if (panel_.library_ == 0)
					DrawSwatch(painter, picture, item);
				else
				{
					painter.fillRect(picture, look(Color::Section));
					const int size = look.Px(40);
					look.Icon(painter, Q(panel_.app.editor.libraries[static_cast<std::size_t>(panel_.library_)].icon),
						QRect(picture.center().x() - size / 2, picture.center().y() - size / 2, size, size), look(Color::Dim));
				}
				if (item == panel_.picked_)
				{
					painter.setPen(QPen(look(Color::Selected), look.Px(3), Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
					const double half = look.Px(3) / 2.0;
					painter.drawRect(QRectF(picture).adjusted(half, half, -half, -half));
				}
				const auto name = Q(item.substr(item.rfind('/') + 1));
				painter.setFont(look.Font(false, 12.0));
				painter.setPen(look(Color::Text));
				const QRect text(place.x() + look.Px(2), picture.bottom() + look.Px(6), Size() - look.Px(4), look.Px(15));
				painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, painter.fontMetrics().elidedText(name, Qt::ElideRight, text.width()));
			}
		}

		int At(const QPoint& at) const
		{
			for (int i = 0; i < static_cast<int>(items_.size()); ++i)
			{
				if (Place(i).contains(at))
					return i;
			}
			return -1;
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			const int i = At(event->position().toPoint());
			if (event->button() == Qt::RightButton && i >= 0)
			{
				auto& favorites = panel_.app.store;
				const auto name = "favorite." + items_[static_cast<std::size_t>(i)];
				QMenu menu(this);
				auto* action = menu.addAction(Favorites);
				action->setCheckable(true);
				action->setChecked(favorites.Is(name, false));
				action->setIcon(action->isChecked() ? Look::Get().IconOf("check") : QIcon());
				if (menu.exec(event->globalPosition().toPoint()))
				{
					if (favorites.Is(name, false))
						favorites.Remove(name);
					else
						favorites.Set(name, "1");
					panel_.Fill();
				}
				return;
			}
			panel_.picked_ = i >= 0 ? items_[static_cast<std::size_t>(i)] : std::string();
			viewport()->update();
		}

	private:
		BrowserPanel& panel_;
		std::vector<std::string> items_;
	};

	BrowserPanel::BrowserPanel(Application& app, AreaHost& host, int area, const std::string& state) : Panel(app, host, area)
	{
		// "0 In This Map"
		if (const auto space = state.find(' '); space != state.npos)
		{
			library_ = std::clamp(static_cast<int>(ParseNumber(state.substr(0, space)).value_or(0.0)), 0, 3);
			folder_ = state.substr(space + 1);
		}
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		auto* header = new HeaderStrip(this);
		header->Add(KindButton(header));
		auto* row = new QWidget(header);
		auto* joined = new QHBoxLayout(row);
		joined->setContentsMargins(0, 0, 0, 0);
		joined->setSpacing(0);
		for (int i = 0; i < 4; ++i)
		{
			auto* button = new Button(row, {}, Q(app.editor.libraries[static_cast<std::size_t>(i)].name));
			if (i > 0)
				button->JoinLeft();
			button->clicked = [this, i] { Pick(i); };
			joined->addWidget(button);
			buttons_.push_back(button);
		}
		header->Add(row);
		static_cast<QHBoxLayout*>(header->layout())->addStretch(1);
		search_ = new SearchField(header);
		search_->setMinimumWidth(Look::Get().Px(60));
		search_->setMaximumWidth(Look::Get().Px(230));
		header->Add(search_, 1000);
		auto* filter = new Button(header, "filter", {}, true);
		SetTip(*filter, "Filter");
		filter->menu = [this](QMenu& menu) {
			for (auto* which : {&inMap_, &favorite_})
			{
				auto* action = menu.addAction(*which ? Look::Get().IconOf("check") : QIcon(), which == &inMap_ ? InThisMap : Favorites);
				action->setCheckable(true);
				action->setChecked(*which);
				QObject::connect(action, &QAction::triggered, this, [this, which] {
					*which = !*which;
					Fill();
				});
			}
		};
		header->Add(filter);
		QObject::connect(search_, &QLineEdit::textChanged, this, [this] { Fill(); });
		layout->addWidget(header);
		auto* body = new QHBoxLayout;
		body->setSpacing(0);
		folders_ = new Folders(*this);
		items_ = new Items(*this);
		body->addWidget(folders_);
		body->addWidget(items_, 1);
		layout->addLayout(body, 1);
		Fill();
	}

	std::string BrowserPanel::State() const
	{
		return NumberText(library_) + " " + folder_;
	}

	void BrowserPanel::Pick(int library)
	{
		library_ = library;
		folder_ = Everything;
		Fill();
	}

	void BrowserPanel::Fill()
	{
		for (int i = 0; i < 4; ++i)
			buttons_[static_cast<std::size_t>(i)]->SetOn(i == library_);
		const auto& all = app.editor.libraries[static_cast<std::size_t>(library_)].items;
		std::set<std::string> names;
		for (const auto& item : all)
		{
			if (auto folder = FolderOf(item); !folder.empty())
				names.insert(std::move(folder));
		}
		std::vector<std::string> folders{Everything, InThisMap, Favorites};
		folders.insert(folders.end(), names.begin(), names.end());
		if (std::ranges::find(folders, folder_) == folders.end())
			folder_ = Everything;
		folders_->Set(std::move(folders));

		const auto search = Lowered(search_->text().toStdString());
		std::set<std::string> used;
		if (folder_ == InThisMap || inMap_)
			used = UsedIn(app.editor.Map().Objects(), library_);
		std::vector<std::string> items;
		for (const auto& item : all)
		{
			const bool in = folder_ == Everything || folder_ == InThisMap || folder_ == Favorites || FolderOf(item) == folder_;
			const bool mine = (folder_ != InThisMap && !inMap_) || used.contains(item);
			const bool liked = (folder_ != Favorites && !favorite_) || app.store.Is("favorite." + item, false);
			if (in && mine && liked && HasText(item, search))
				items.push_back(item);
		}
		items_->Set(std::move(items));
	}

	void BrowserPanel::Tell(Editor::What what)
	{
		if (what == Editor::What::Map)
			Fill();
	}
}
