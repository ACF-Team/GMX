#include "editor_qt/preferences.h"

#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/settings.h"
#include "editor_qt/look.h"
#include "editor_qt/panel.h"
#include "editor_qt/property_view.h"
#include "editor_qt/widgets.h"

#include <QAbstractScrollArea>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>
#include <cstring>
#include <ranges>

namespace gmx::editor
{
	class PreferencesWindow::Sections : public QWidget
	{
	public:
		explicit Sections(PreferencesWindow& window) : QWidget(&window), window_(window) { setFixedWidth(Look::Get().Px(190)); }

		static const std::vector<std::string>& Names()
		{
			static const std::vector<std::string> names{"Interface", "Themes", "Viewport", "Navigation", "Keymap", "Game Data"};
			return names;
		}

	protected:
		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(this);
			painter.fillRect(rect(), look(Color::Section));
			for (int i = 0; i < static_cast<int>(Names().size()); ++i)
			{
				const auto& name = Names()[static_cast<std::size_t>(i)];
				const QRect row(0, look.Px(8 + i * 30), width(), look.Px(30));
				const bool on = name == window_.Section();
				if (on)
					painter.fillRect(row, look(Color::Selected));
				look.Text(painter, row.adjusted(look.Px(12), 0, -look.Px(12), 0), Q(name), look(on ? Color::SelectedText : Color::Text));
			}
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			const int row = (static_cast<int>(event->position().y()) - Look::Get().Px(8)) / Look::Get().Px(30);
			if (row >= 0 && row < static_cast<int>(Names().size()))
				window_.Pick(Names()[static_cast<std::size_t>(row)]);
		}

	private:
		PreferencesWindow& window_;
	};

	/// Rows with a name, something at the right and a check or not
	class PreferencesWindow::Rows : public QAbstractScrollArea
	{
	public:
		struct Row
		{
			QString name;
			QString right;
			std::optional<bool> check;
			bool on = false;
			bool heading = false;
			std::function<void(bool atRight)> clicked;
			std::function<void()> reset;
			struct KeyCell
			{
				QString text;
				/// The commands it's the key of too
				QString clash;
				std::function<void(const QRect& at)> change;
				std::function<void()> remove;
			};
			std::vector<KeyCell> keys;
			/// For rows with keys
			std::function<void(const QRect& at)> add;
		};

		explicit Rows(QWidget* parent) : QAbstractScrollArea(parent)
		{
			viewport()->setMouseTracking(true);
			setFrameShape(QFrame::NoFrame);
			setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		}

		void Set(std::vector<Row> rows)
		{
			rows_ = std::move(rows);
			Range();
		}

		int Tall() const { return static_cast<int>(rows_.size()) * RowHeight() + 2; }

	protected:
		static int RowHeight() { return Look::Get().Px(30); }

		/// Something at a row's right end that can be clicked
		struct Part
		{
			QRect rect;
			const char* icon = nullptr;
			const Row::KeyCell* key = nullptr;
			QString tip;
			std::function<void()> run;
		};

		std::vector<Part> PartsOf(int i) const
		{
			const auto& look = Look::Get();
			const auto& row = rows_[static_cast<std::size_t>(i)];
			const QRect line(1, 1 + i * RowHeight() - verticalScrollBar()->value(), viewport()->width() - 2, RowHeight());
			std::vector<Part> parts;
			const int tall = look.Px(22), top = line.y() + (line.height() - tall) / 2;
			int end = line.right() + 1 - look.Px(8);
			auto part = [&](int wide, const char* icon, const char* tip, std::function<void()> run) { parts.push_back({QRect(end -= wide, top, wide, tall), icon, nullptr, tip, std::move(run)}); };
			if (row.reset)
				part(tall, "undo", "Restore", row.reset);
			else
				end -= tall;
			if (!row.add)
				return parts;
			part(tall, "plus", "Add", [add = row.add, at = QRect(end - tall, top, tall, tall)] { add(at); });
			for (const auto& key : std::views::reverse(row.keys))
			{
				end -= look.Px(4);
				const int right = end;
				part(tall, "close", "Remove", key.remove);
				end -= look.TextWidth(key.text) + look.Px(9);
				const QRect cell(end, top, right - end, tall);
				parts.push_back({cell, nullptr, &key, key.clash, [change = key.change, cell] { change(cell); }});
			}
			return parts;
		}

		void Range()
		{
			verticalScrollBar()->setRange(0, std::max(0, Tall() - viewport()->height()));
			verticalScrollBar()->setPageStep(viewport()->height());
			verticalScrollBar()->setSingleStep(RowHeight());
			viewport()->update();
		}

		void resizeEvent(QResizeEvent*) override { Range(); }

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(viewport());
			const int shift = verticalScrollBar()->value();
			const QRect box(0, 0, viewport()->width(), std::min(viewport()->height(), Tall()));
			painter.fillRect(viewport()->rect(), look(Color::Panel));
			painter.fillRect(box, look(Color::Line));
			painter.setClipRect(box.adjusted(1, 1, -1, -1));
			painter.fillRect(box, look(Color::Field));
			for (int i = shift / RowHeight(); i < static_cast<int>(rows_.size()) && i * RowHeight() - shift < viewport()->height(); ++i)
			{
				const auto& row = rows_[static_cast<std::size_t>(i)];
				const QRect line(1, 1 + i * RowHeight() - shift, box.width() - 2, RowHeight());
				if (row.on)
					painter.fillRect(line, look(Color::Selected));
				else if (row.heading)
					painter.fillRect(line, look(Color::Section));
				else if (i % 2 == 1)
					painter.fillRect(line, look(Color::Rows));
				int x = line.x() + look.Px(12);
				if (row.check)
				{
					const int size = look.Px(18);
					const QRect place(x, line.y() + (line.height() - size) / 2, size, size);
					painter.fillRect(place, look(*row.check ? Color::Selected : Color::Check));
					if (*row.check)
						look.Icon(painter, "check", place.adjusted(1, 1, -1, -1), look(Color::SelectedText));
					else
						painter.fillRect(place.adjusted(1, 1, -1, -1), look(Color::Field));
					x += size + look.Px(10);
				}
				const auto parts = PartsOf(i);
				int end = line.right() - look.Px(12);
				for (const auto& part : parts)
					end = std::min(end, part.rect.x());
				const int right = look.TextWidth(row.right) + 1;
				look.Text(painter, {x, line.y(), std::max(0, end - right - look.Px(10) - x), line.height()}, row.name, look(row.on ? Color::SelectedText : Color::Text), Qt::AlignLeft, row.heading);
				look.Text(painter, {end - right, line.y(), right, line.height()}, row.right, look(row.on ? Color::SelectedDim : Color::Dim));
				for (const auto& part : parts)
				{
					if (part.key)
						painter.fillRect(part.rect, look(Color::Section));
				}
				for (const auto& part : parts)
				{
					const bool hot = part.rect.contains(mouse_);
					if (part.key)
						look.Text(painter, part.rect.adjusted(look.Px(8), 0, 0, 0), part.key->text, look(!part.key->clash.isEmpty() ? Color::AxisX : hot ? Color::Text : Color::Label));
					else
					{
						const int size = look.Px(!std::strcmp(part.icon, "close") ? 12 : 16);
						look.Icon(painter, part.icon, QRectF(QRectF(part.rect).center() - QPointF(size, size) / 2.0, QSizeF(size, size)), look(hot ? Color::Text : Color::Dim));
					}
				}
			}
		}

		void mousePressEvent(QMouseEvent* event) override
		{
			const int i = (static_cast<int>(event->position().y()) + verticalScrollBar()->value()) / RowHeight();
			if (event->button() != Qt::LeftButton || i < 0 || i >= static_cast<int>(rows_.size()))
				return;
			// it can fill these again
			HideTip();
			for (const auto& part : PartsOf(i))
			{
				// a key's own cross is over it
				if (part.rect.contains(event->position().toPoint()))
				{
					const auto run = part.run;
					return run();
				}
			}
			if (const auto clicked = rows_[static_cast<std::size_t>(i)].clicked)
				clicked(event->position().x() > viewport()->width() / 2);
		}

		void mouseMoveEvent(QMouseEvent* event) override
		{
			mouse_ = event->position().toPoint();
			viewport()->update();
			const int i = (mouse_.y() + verticalScrollBar()->value()) / RowHeight();
			if (i >= 0 && i < static_cast<int>(rows_.size()))
			{
				for (const auto& part : PartsOf(i))
				{
					if (part.rect.contains(mouse_))
						return ShowTip({viewport()->mapToGlobal(part.rect.topLeft()), part.rect.size()}, part.tip, {});
				}
			}
			HideTip();
		}

		bool viewportEvent(QEvent* event) override
		{
			if (event->type() == QEvent::Leave)
			{
				mouse_ = {-1, -1};
				HideTip();
				viewport()->update();
			}
			return QAbstractScrollArea::viewportEvent(event);
		}

	private:
		QPoint mouse_{-1, -1};
		std::vector<Row> rows_;
	};

	PreferencesWindow::PreferencesWindow(Application& app, std::string section) : app_(app), section_(std::move(section))
	{
		const auto& look = Look::Get();
		if (std::ranges::find(Sections::Names(), section_) == Sections::Names().end())
			section_ = Sections::Names().front();
		setAttribute(Qt::WA_DeleteOnClose);
		setWindowTitle("Preferences");
		resize(QSize(look.Px(860), look.Px(572)).boundedTo(screen()->availableSize() * 0.9));
		auto* layout = new QHBoxLayout(this);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(0);
		sections_ = new Sections(*this);
		layout->addWidget(sections_);
		Fill();
	}

	void PreferencesWindow::Pick(const std::string& section)
	{
		section_ = section;
		sections_->update();
		Fill();
	}

	void PreferencesWindow::paintEvent(QPaintEvent*)
	{
		QPainter(this).fillRect(rect(), Look::Get()(Color::Panel));
	}

	void PreferencesWindow::keyPressEvent(QKeyEvent* event)
	{
		if (event->key() == Qt::Key_Escape)
			close();
	}

	PropertyRow PreferencesWindow::Number(const char* label, const char* name, double fallback, double min, double max, double step, const char* unit)
	{
		PropertyRow row;
		row.label = label;
		auto& property = row.fields.emplace_back();
		property.kind = Property::Kind::Number;
		property.value = app_.store.Number(name, fallback);
		property.min = min;
		property.max = max;
		property.step = step;
		property.unit = unit;
		property.set = [this, name](const Value& to, bool) {
			app_.store.Set(name, std::get<double>(to));
			app_.SavePreferences();
		};
		return row;
	}

	PropertyRow PreferencesWindow::Check(const char* label, const char* name, bool fallback)
	{
		PropertyRow row;
		row.label = label;
		auto& property = row.fields.emplace_back();
		property.kind = Property::Kind::Check;
		property.value = app_.store.Is(name, fallback);
		property.set = [this, name](const Value& to, bool) {
			app_.store.Set(name, std::get<bool>(to) ? "1" : "0");
			app_.SavePreferences();
		};
		return row;
	}

	namespace
	{
		/// Waits for a key
		class KeyBox : public QWidget
		{
		public:
			KeyBox(QWidget* parent, std::function<void(std::optional<Key>)> done) : QWidget(parent), done_(std::move(done))
			{
				setFocusPolicy(Qt::ClickFocus);
				setProperty("takesKeys", true);
			}

		protected:
			void paintEvent(QPaintEvent*) override
			{
				const auto& look = Look::Get();
				QPainter painter(this);
				painter.fillRect(rect(), look(Color::Selected));
				look.Text(painter, rect(), "Press a key", look(Color::SelectedText), Qt::AlignHCenter);
			}

			void keyPressEvent(QKeyEvent* event) override
			{
				if (event->key() == Qt::Key_Escape)
					return Finish(std::nullopt);
				if (auto key = KeyOf(*event))
					Finish(std::move(key));
			}

			bool event(QEvent* event) override
			{
				// Tab too
				if (event->type() == QEvent::KeyPress)
				{
					keyPressEvent(static_cast<QKeyEvent*>(event));
					return true;
				}
				return QWidget::event(event);
			}

			void focusOutEvent(QFocusEvent*) override { Finish(std::nullopt); }

		private:
			void Finish(std::optional<Key> key)
			{
				if (auto done = std::exchange(done_, nullptr))
				{
					hide();
					deleteLater();
					done(std::move(key));
				}
			}

			std::function<void(std::optional<Key>)> done_;
		};
	}

	void PreferencesWindow::Fill()
	{
		const auto& look = Look::Get();
		if (page_)
		{
			page_->hide();
			layout()->removeWidget(page_);
			page_->deleteLater();
		}
		page_ = new QWidget(this);
		static_cast<QHBoxLayout*>(layout())->addWidget(page_, 1);
		auto* all = new QVBoxLayout(page_);
		all->setContentsMargins(look.Px(16), look.Px(16), look.Px(16), look.Px(16));
		all->setSpacing(0);

		auto properties = [&](std::vector<PropertyRow> rows) {
			auto* view = new PropertyView(page_, false, 200);
			view->Show(std::move(rows), {});
			view->setMaximumWidth(look.Px(460));
			all->addWidget(view);
			all->addStretch(1);
		};
		auto list = [&](std::vector<Rows::Row> rows, bool whole) {
			auto* shown = new Rows(page_);
			shown->Set(std::move(rows));
			if (whole)
				all->addWidget(shown, 1);
			else
			{
				shown->setFixedHeight(std::min(shown->Tall(), look.Px(480)));
				all->addWidget(shown);
				all->addStretch(1);
			}
			return shown;
		};
		auto heading = [&](const char* text, std::function<void()> add) {
			auto* row = new QHBoxLayout;
			row->addWidget(new Label(page_, text, Qt::AlignLeft, true), 1);
			auto* plus = new Button(page_, "plus");
			plus->setFixedWidth(look.Px(34));
			plus->clicked = std::move(add);
			row->addWidget(plus);
			all->addLayout(row);
			all->addSpacing(look.Px(8));
		};

		if (section_ == "Interface")
		{
			auto scale = Number("Resolution Scale", "scale", 1.0, 0.5, 3.0, 0.05, "");
			scale.fields[0].decimals = 2;
			// every window is made again
			scale.fields[0].atEnd = true;
			scale.fields[0].set = [this](const Value& to, bool) {
				QMetaObject::invokeMethod(&app_, [&app = app_, scale = std::get<double>(to)] { app.UseLook(Look::Get().Current().name, scale); }, Qt::QueuedConnection);
			};
			properties({std::move(scale)});
		}
		else if (section_ == "Themes")
		{
			std::vector<Rows::Row> rows;
			for (const auto& theme : look.Themes())
			{
				rows.push_back({Q(theme.name), {}, {}, theme.name == look.Current().name, false, [this, name = theme.name](bool) {
					QMetaObject::invokeMethod(&app_, [&app = app_, name] { app.UseLook(name, Look::Get().Scale()); }, Qt::QueuedConnection);
				}, nullptr, {}, nullptr});
			}
			heading("Themes", [this] { app_.AddTheme(); });
			list(std::move(rows), false);
		}
		else if (section_ == "Viewport")
			properties({Number("Smooth View", "smooth_view", 200.0, 0.0, 1000.0, 10.0, " ms")});
		else if (section_ == "Navigation")
			properties({Check("Zoom to Mouse Position", "zoom_to_mouse", true), Check("Invert Scroll Zoom", "invert_zoom", false)});
		else if (section_ == "Keymap")
		{
			auto* search = new SearchField(page_);
			all->addWidget(search);
			all->addSpacing(look.Px(8));
			auto* rows = list({}, true);
			auto fill = [this, rows, search] {
				std::vector<Rows::Row> shown;
				const auto text = Lowered(search->text().toStdString());
				auto& editor = app_.editor;
				for (const char* place : {"Window", "3D View", "Object Mode", "Mesh", "Sculpt", "Terrain", "Outliner"})
				{
					const auto first = shown.size();
					for (const auto& command : editor.commands.All())
					{
						const auto keys = editor.keymap.Of(command.id);
						if (command.place != place || (!HasText(command.text, text) && !HasText(KeysText(keys), text)))
							continue;
						if (shown.size() == first)
							shown.push_back({place, {}, {}, false, true, nullptr, nullptr, {}, nullptr});
						Rows::Row made;
						made.name = Q(command.text);
						auto put = [this, search, id = command.id](const std::optional<Keys>& to) {
							if (to)
								app_.editor.keymap.Set(id, *to);
							else
								app_.editor.keymap.Reset(id);
							app_.SavePreferences();
							emit search->textChanged(search->text());
						};
						// in place of one it has, or one more
						auto ask = [rows, keys, put](std::size_t which, const QRect& at) {
							auto* box = new KeyBox(rows->viewport(), [keys, put, which](std::optional<Key> key) {
								if (!key || std::ranges::find(keys, *key) != keys.end())
									return;
								auto changed = keys;
								changed.resize(std::max(changed.size(), which + 1));
								changed[which] = *key;
								put(changed);
							});
							const int wide = std::max(at.width(), Look::Get().Px(110));
							box->setGeometry(at.right() + 1 - wide, at.y(), wide, at.height());
							box->show();
							box->setFocus();
						};
						for (std::size_t i = 0; i < keys.size(); ++i)
						{
							QStringList clash;
							for (const auto* other : editor.keymap.Clashes(command.id, keys[i]))
								clash.push_back(Q(other->text));
							made.keys.push_back({Q(keys[i].Text()), clash.join(", "), [ask, i](const QRect& at) { ask(i, at); }, [put, keys, i] {
								auto changed = keys;
								changed.erase(changed.begin() + static_cast<std::ptrdiff_t>(i));
								put(changed);
							}});
						}
						made.add = [ask, count = keys.size()](const QRect& at) { ask(count, at); };
						if (editor.keymap.Changed(command.id))
							made.reset = [put] { put(std::nullopt); };
						shown.push_back(std::move(made));
					}
				}
				rows->Set(std::move(shown));
			};
			QObject::connect(search, &QLineEdit::textChanged, page_, fill);
			fill();
		}
		else if (section_ == "Game Data")
		{
			heading("FGDs", [this] {
				const auto files = QFileDialog::getOpenFileNames(this, {}, {}, "*.fgd");
				for (const auto& file : files)
					AddFgd(app_.editor, app_.store, file.toStdString());
				app_.SavePreferences();
				Fill();
			});
			std::vector<Rows::Row> rows;
			for (std::size_t i = 0; i < app_.editor.fgds.size(); ++i)
			{
				const auto& fgd = app_.editor.fgds[i];
				rows.push_back({Q(fgd.file), Q(fgd.from), fgd.on, false, false, [this, i](bool) {
					SetFgd(app_.editor, app_.store, i, !app_.editor.fgds[i].on);
					app_.SavePreferences();
					Fill();
				}, nullptr, {}, nullptr});
			}
			if (!rows.empty())
				list(std::move(rows), false);
			else
				all->addStretch(1);
		}
		else
			all->addStretch(1);
		if (isVisible())
			page_->show();
	}
}
