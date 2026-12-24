#include "editor_qt/browser.h"

#include "editor_qt/application.h"
#include "editor_qt/drag.h"
#include "editor_qt/logic/make_paint.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/look.h"
#include "editor_qt/swatch.h"
#include "editor_qt/view_panel.h"
#include "editor_qt/widgets.h"
#include "editor_qt/windows.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		constexpr const char* Everything = "All";
		constexpr const char* InThisMap = "In This Map";
		constexpr const char* Favorites = "Favorites";
		/// What sound scripts have
		constexpr const char* FromScripts = "Game Sounds";
		/// More are looked through on another thread
		constexpr std::size_t FewObjects = 20000;
	}

	class Browser::Folders : public QAbstractScrollArea
	{
	public:
		struct Row
		{
			std::string folder;
			int depth = 0;
			/// Whether there are any in it, and whether they're shown
			bool more = false;
			bool open = false;
		};

		explicit Folders(Browser& browser) : QAbstractScrollArea(&browser), browser_(browser)
		{
			setFrameShape(QFrame::NoFrame);
			setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			setMinimumHeight(0);
		}

		void Set(std::vector<Row> rows)
		{
			rows_ = std::move(rows);
			Range();
		}

		void GoTo(const std::string& folder)
		{
			const auto row = std::ranges::find(rows_, folder, &Row::folder);
			if (row == rows_.end())
				return;
			const int top = Top() + static_cast<int>(row - rows_.begin()) * High();
			auto* bar = verticalScrollBar();
			bar->setValue(std::clamp(bar->value(), top + High() - viewport()->height(), top));
		}

	protected:
		int High() const { return Look::Get().Px(24); }
		int Top() const { return Look::Get().Px(6); }

		void Range()
		{
			verticalScrollBar()->setRange(0, std::max(0, static_cast<int>(rows_.size()) * High() + 2 * Top() - viewport()->height()));
			verticalScrollBar()->setPageStep(viewport()->height());
			verticalScrollBar()->setSingleStep(High());
			viewport()->update();
		}

		void resizeEvent(QResizeEvent*) override { Range(); }

		int Arrow(const Row& row) const { return viewport()->width() - Look::Get().Px(row.more ? 24 : 0); }

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(viewport());
			painter.fillRect(viewport()->rect(), look(Color::Section));
			const int first = std::max(0, (verticalScrollBar()->value() - Top()) / High());
			for (int i = first; i < static_cast<int>(rows_.size()); ++i)
			{
				const QRect at(0, Top() + i * High() - verticalScrollBar()->value(), viewport()->width(), High());
				if (at.y() > viewport()->height())
					break;
				const auto& row = rows_[static_cast<std::size_t>(i)];
				const bool on = row.folder == browser_.shown_;
				if (on)
					painter.fillRect(at, look(Color::Selected));
				const auto color = look(on ? Color::SelectedText : Color::Text);
				const int size = look.Px(16), left = look.Px(10) + row.depth * look.Px(14), top = at.y() + (High() - size) / 2;
				const char* icon = i == 0 ? "view" : i == 1 ? "world" : i == 2 ? "favorite" : row.folder == FromScripts ? "sound" : "folder";
				const bool folder = icon == std::string_view("folder");
				look.Icon(painter, icon, QRect(left, top, size, size), folder && !on ? look(Color::Folder) : color);
				look.Text(painter, QRect(QPoint(left + look.Px(22), at.y()), QPoint(Arrow(row) - look.Px(4), at.bottom())), Q(std::string_view(row.folder).substr(row.folder.rfind('/') + 1)), color);
				if (row.more)
					look.Icon(painter, row.open ? "down" : "right", QRect(Arrow(row), top, size, size), on ? color : look(Color::Dim));
			}
		}

		void mousePressEvent(QMouseEvent* event) override { Press(*event, false); }
		void mouseDoubleClickEvent(QMouseEvent* event) override { Press(*event, true); }

		void Press(const QMouseEvent& event, bool twice)
		{
			const int at = (static_cast<int>(event.position().y()) - Top() + verticalScrollBar()->value()) / High();
			if (event.button() != Qt::LeftButton || at < 0 || at >= static_cast<int>(rows_.size()))
				return;
			const auto row = rows_[static_cast<std::size_t>(at)];
			const bool arrow = row.more && event.position().x() >= Arrow(row);
			if (row.more && (arrow || twice))
			{
				if (!browser_.open_.erase(row.folder))
					browser_.open_.insert(row.folder);
			}
			if (!arrow)
				browser_.Folder() = row.folder;
			browser_.Fill();
		}

	private:
		Browser& browser_;
		std::vector<Row> rows_;
	};

	class Browser::Items : public QAbstractScrollArea
	{
	public:
		explicit Items(Browser& browser) : QAbstractScrollArea(&browser), browser_(browser)
		{
			setFrameShape(QFrame::NoFrame);
			setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			setMinimumSize(0, 0);
			viewport()->setMouseTracking(true);
		}

		/// What the names are in has to come with them
		void Set(std::vector<std::string_view> items, std::vector<std::shared_ptr<const void>> owners)
		{
			items_ = std::move(items);
			owners_ = std::move(owners);
			Range();
		}

		void GoTo(std::string_view item)
		{
			const auto found = std::ranges::find(items_, item);
			if (found == items_.end())
				return;
			const auto row = Place(static_cast<int>(found - items_.begin())).translated(0, verticalScrollBar()->value());
			auto* bar = verticalScrollBar();
			bar->setValue(std::clamp(bar->value(), row.bottom() + Gap() - viewport()->height(), row.top() - Gap()));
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
			// the last picture asked for is made first
			for (int i = end - 1; i >= first; --i)
			{
				const auto place = Place(i);
				const std::string item(items_[static_cast<std::size_t>(i)]);
				const QRect picture(place.topLeft(), QSize(Size(), Size()));
				if (browser_.library_ == 0)
					DrawMaterial(painter, picture, item);
				else
				{
					painter.fillRect(picture, look(Color::Section));
					const int size = look.Px(40);
					look.Icon(painter, Q(browser_.app_.editor.libraries[browser_.library_].icon),
						QRect(picture.center().x() - size / 2, picture.center().y() - size / 2, size, size), look(Color::Dim));
				}
				if (item == browser_.Picked())
				{
					painter.setPen(QPen(look(Color::Selected), look.Px(3), Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
					const double half = look.Px(3) / 2.0;
					painter.drawRect(QRectF(picture).adjusted(half, half, -half, -half));
				}
				const auto name = Q(item.substr(item.rfind('/') + 1));
				painter.setFont(look.Font(false, 12.0));
				painter.setPen(look(Color::Text));
				const QRect text(place.x() + look.Px(2), picture.bottom() + look.Px(6), Size() - look.Px(4), look.Px(15));
				painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, painter.fontMetrics().elidedText(name, Qt::ElideMiddle, text.width()));
			}
		}

		void mouseMoveEvent(QMouseEvent* event) override
		{
			if (!carried_.empty())
			{
				if (!carrying_ && (event->position() - pressed_).manhattanLength() < QApplication::startDragDistance())
					return;
				carrying_ = true;
				HideTip();
				viewport()->setCursor(dynamic_cast<ViewPanel*>(browser_.app_.PanelAt(event->globalPosition().toPoint())) ? Qt::DragCopyCursor : Qt::ForbiddenCursor);
				return;
			}
			const int i = At(event->position().toPoint());
			if (i < 0)
				HideTip();
			else
				ShowTipOn(*viewport(), Place(i), Q(items_[static_cast<std::size_t>(i)]));
		}

		void wheelEvent(QWheelEvent* event) override
		{
			HideTip();
			QAbstractScrollArea::wheelEvent(event);
		}

		int At(const QPoint& at) const
		{
			const int across = (at.x() - Gap()) / (Size() + Gap()), down = (at.y() + verticalScrollBar()->value() - Gap()) / High();
			const int i = down * Across() + across;
			return at.x() >= Gap() && across < Across() && i >= 0 && i < static_cast<int>(items_.size()) && Place(i).contains(at) ? i : -1;
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			const int i = At(event->position().toPoint());
			if (event->button() == Qt::RightButton && i >= 0)
			{
				auto& favorites = browser_.app_.store;
				const auto name = "favorite." + std::string(items_[static_cast<std::size_t>(i)]);
				QMenu menu(this);
				AddCheck(menu, Favorites, favorites.Is(name, false));
				if (menu.exec(event->globalPosition().toPoint()))
				{
					if (favorites.Is(name, false))
						favorites.Remove(name);
					else
						favorites.Set(name, "1");
					browser_.Fill();
				}
				return;
			}
			const auto item = std::string(i >= 0 ? items_[static_cast<std::size_t>(i)] : std::string_view());
			if (event->button() == Qt::LeftButton && browser_.library_ == 3 && !item.empty())
				browser_.app_.PlaySound(item);
			if (browser_.choose)
			{
				if (event->button() == Qt::LeftButton && !item.empty())
				{
					browser_.chosen = item;
					viewport()->update();
					browser_.choose(item);
				}
				return;
			}
			browser_.app_.editor.Pick(browser_.library_, item);
			viewport()->update();
			if (event->button() != Qt::LeftButton || item.empty())
				return;
			carried_ = item;
			pressed_ = event->position();
			MouseDrag::Begin(*this, event->button(), [this] { LetGo(); });
		}

		void mouseDoubleClickEvent(QMouseEvent* event) override
		{
			if (browser_.chooseLast && event->button() == Qt::LeftButton && At(event->position().toPoint()) >= 0)
				browser_.chooseLast();
			else
				mousePressEvent(event);
		}

		void mouseReleaseEvent(QMouseEvent* event) override
		{
			if (event->button() != Qt::LeftButton)
				return;
			const bool dropped = carrying_;
			const auto item = carried_;
			LetGo();
			const auto at = event->globalPosition().toPoint();
			if (auto* view = dropped ? dynamic_cast<ViewPanel*>(browser_.app_.PanelAt(at)) : nullptr)
			{
				browser_.app_.SetCurrent(view);
				Drop(browser_.app_.editor, browser_.library_, item, view->Canvas().From(at, event->modifiers()));
			}
		}

	private:
		void LetGo()
		{
			carried_.clear();
			carrying_ = false;
			viewport()->unsetCursor();
		}

		Browser& browser_;
		std::vector<std::string_view> items_;
		std::vector<std::shared_ptr<const void>> owners_;
		/// Held with the mouse, for a view
		std::string carried_;
		bool carrying_ = false;
		QPointF pressed_;
	};

	Browser::Browser(Application& app, QWidget* parent) : QWidget(parent), app_(app), again_(new QTimer(this))
	{
		folders_.fill(Everything);
		auto* layout = new QHBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		tree_ = new Folders(*this);
		list_ = new Items(*this);
		layout->addWidget(tree_);
		layout->addWidget(list_, 1);
		again_->setSingleShot(true);
		QObject::connect(again_, &QTimer::timeout, this, [this] { Fill(); });
	}

	Browser::~Browser() = default;

	std::string Browser::State() const
	{
		auto text = NumberText(static_cast<double>(library_)) + " ";
		for (std::size_t i = 0; i < 4; ++i)
			text += (i > 0 ? "\n" : "") + folders_[(library_ + i) % 4];
		return text;
	}

	void Browser::Read(const std::string& state)
	{
		// "0 In This Map", then the other libraries' folders, a line each
		const auto space = state.find(' ');
		if (space == state.npos)
			return;
		library_ = static_cast<std::size_t>(std::clamp(ParseNumber(state.substr(0, space)).value_or(0.0), 0.0, 3.0));
		auto rest = std::string_view(state).substr(space + 1);
		for (std::size_t i = 0; i < 4 && !rest.empty(); ++i)
		{
			const auto line = rest.substr(0, rest.find('\n'));
			folders_[(library_ + i) % 4] = line;
			rest.remove_prefix(std::min(rest.size(), line.size() + 1));
		}
	}

	void Browser::resizeEvent(QResizeEvent*)
	{
		tree_->setFixedWidth(std::min(Look::Get().Px(196), width() * 2 / 5));
	}

	const std::string& Browser::Picked() const
	{
		return choose ? chosen : app_.editor.picked[library_];
	}

	void Browser::Show(std::size_t library)
	{
		if (library != library_)
		{
			stale_ = true;
			used_.reset();
			++count_;
		}
		library_ = library;
		Fill();
	}

	void Browser::Search(const std::string& text)
	{
		search_ = text;
		Fill();
	}

	void Browser::GoTo(const std::string& item)
	{
		const auto slash = item.rfind('/');
		if (slash == item.npos)
			Folder() = library_ == 3 && !item.empty() ? FromScripts : Everything;
		else
		{
			Folder() = item.substr(0, slash);
			for (auto end = item.find('/'); end < slash; end = item.find('/', end + 1))
				open_.insert(item.substr(0, end));
		}
		Fill();
		tree_->GoTo(shown_);
		list_->GoTo(item);
	}

	Names Browser::Liked() const
	{
		Names names;
		for (auto& name : app_.store.Under("favorite."))
			names.insert(std::move(name));
		return names;
	}

	void Browser::FillFolders()
	{
		const auto& items = app_.editor.libraries[library_].items;
		if (items_ != items)
		{
			items_ = items;
			all_ = FoldersOf(*items_);
		}
		const auto& wanted = Folder();
		shown_ = wanted == InThisMap || wanted == Favorites || (wanted == FromScripts && library_ == 3) || std::ranges::contains(all_, wanted) ? wanted : Everything;
		std::vector<Folders::Row> rows{{Everything}, {InThisMap}, {Favorites}};
		if (library_ == 3)
			rows.push_back({FromScripts});
		// all in a closed one comes after it
		std::string closed;
		for (std::size_t i = 0; i < all_.size(); ++i)
		{
			const auto& folder = all_[i];
			if (!closed.empty() && folder.starts_with(closed))
				continue;
			const bool more = i + 1 < all_.size() && all_[i + 1].starts_with(folder + "/"), open = more && open_.contains(folder);
			rows.push_back({folder, static_cast<int>(std::ranges::count(folder, '/')), more, open});
			closed = open ? std::string() : folder + "/";
		}
		tree_->Set(std::move(rows));
	}

	bool Browser::FindUsed()
	{
		// one that's at it fills again when it's done
		if (!stale_ || busy_)
			return used_ != nullptr;
		stale_ = false;
		const auto& map = app_.editor.Map().Objects();
		UsedNames find(app_.editor, library_);
		if (map.Size() <= FewObjects)
		{
			used_ = std::make_shared<const Names>(find.In(map));
			return true;
		}
		busy_ = true;
		looking_ = std::jthread([self = QPointer(this), &app = app_, count = count_, find = std::move(find), objects = map] {
			auto names = std::make_shared<const Names>(find.In(objects));
			QMetaObject::invokeMethod(&app, [self, count, names = std::move(names)] {
				if (!self)
					return;
				self->busy_ = false;
				if (self->count_ == count)
					self->used_ = names;
				self->Fill();
			}, Qt::QueuedConnection);
		});
		return used_ != nullptr;
	}

	void Browser::Fill()
	{
		FillFolders();
		BrowseChoice choice;
		choice.words = SearchWords(search_);
		choice.loose = shown_ == FromScripts;
		if (shown_ != Everything && shown_ != InThisMap && shown_ != Favorites && !choice.loose)
			choice.folder = shown_;
		if (shown_ == InThisMap || inMap)
		{
			if (!FindUsed())
				return list_->Set({}, {});
			choice.used = used_.get();
		}
		if (shown_ == Favorites || favorite)
		{
			liked_ = std::make_shared<const Names>(Liked());
			choice.liked = liked_.get();
		}
		auto shown = Browse(*items_, choice);
		// favorites are kept without what they're of
		if (choice.liked && !choice.used)
			std::erase_if(shown, [&](std::string_view item) { return !std::ranges::binary_search(*items_, item, std::less<>()); });
		list_->Set(std::move(shown), {items_, used_, liked_});
	}

	void Browser::Tell(Editor::What what)
	{
		if (what == Editor::What::Map || what == Editor::What::Content)
		{
			stale_ = true;
			used_.reset();
			++count_;
			Fill();
		}
		else if (what == Editor::What::Objects)
		{
			stale_ = true;
			// not with each step of a drag
			if ((shown_ == InThisMap || inMap) && !again_->isActive())
				again_->start(300);
		}
		else if (what == Editor::What::Tools || (what == Editor::What::Pictures && library_ == 0))
			list_->viewport()->update();
	}

	namespace
	{
		class BrowsePopup : public QWidget
		{
		public:
			BrowsePopup(Application& app, QWidget& under, std::size_t library, const std::string& now, std::function<void(const std::string&, bool)> picked) : QWidget(&under, Qt::Popup)
			{
				setAttribute(Qt::WA_DeleteOnClose);
				const auto& look = Look::Get();
				auto* layout = new QVBoxLayout(this);
				layout->setContentsMargins(1, 1, 1, 1);
				layout->setSpacing(0);
				auto* search = new SearchField(this);
				browser_ = new Browser(app, this);
				layout->addWidget(search);
				layout->addWidget(browser_, 1);
				search->done = [this](bool apply) {
					if (!apply)
						close();
				};
				QObject::connect(search, &QLineEdit::textChanged, this, [this](const QString& text) { browser_->Search(text.toStdString()); });
				browser_->chosen = now;
				browser_->choose = [this, library, picked = std::move(picked)](const std::string& item) {
					// what it changes may be what it's under
					const auto run = picked;
					const bool again = std::exchange(chose_, true);
					// sounds are listened to one after the other
					if (library != 3)
						close();
					run(item, again);
				};
				browser_->chooseLast = [this] { close(); };
				QRect at(under.mapToGlobal(QPoint(under.width(), under.height())) - QPoint(look.Px(640), 0), QSize(look.Px(640), look.Px(420)));
				if (OnScreen(at).top() < at.top())
					at.moveBottom(under.mapToGlobal(QPoint()).y() - 1);
				setGeometry(OnScreen(at));
				browser_->Show(library);
				show();
				// once it has its size
				QTimer::singleShot(0, this, [this, now] { browser_->GoTo(now); });
				search->setFocus();
			}

			void Tell(Editor::What what) { browser_->Tell(what); }

		protected:
			void paintEvent(QPaintEvent*) override
			{
				QPainter painter(this);
				painter.fillRect(rect(), Look::Get()(Color::Line));
			}

		private:
			Browser* browser_;
			bool chose_ = false;
		};
	}

	void TellBrowsing(Editor::What what)
	{
		if (auto* popup = dynamic_cast<BrowsePopup*>(QApplication::activePopupWidget()))
			popup->Tell(what);
	}

	void BrowseFrom(QWidget& under, std::size_t library, const std::string& now, std::function<void(const std::string&, bool)> picked)
	{
		for (auto* each = &under; each; each = each->parentWidget())
		{
			if (auto* panel = dynamic_cast<Panel*>(each))
			{
				new BrowsePopup(panel->app, under, library, now, std::move(picked));
				return;
			}
		}
	}
}
