#include "editor_qt/choice_list.h"

#include "editor_qt/look.h"
#include "editor_qt/widgets.h"
#include "editor_qt/windows.h"

#include <QAbstractScrollArea>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>

namespace gmx::editor
{
	class ChoiceList::Rows : public QAbstractScrollArea
	{
	public:
		explicit Rows(ChoiceList& list) : QAbstractScrollArea(&list), list_(list)
		{
			setFrameShape(QFrame::NoFrame);
			setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			setFocusPolicy(Qt::NoFocus);
			viewport()->setMouseTracking(true);
		}

		std::vector<Choice> shown;
		int on = 0;

		static int Row() { return Look::Get().Px(24); }

		void Update()
		{
			verticalScrollBar()->setRange(0, std::max(0, static_cast<int>(shown.size()) * Row() - viewport()->height()));
			verticalScrollBar()->setPageStep(viewport()->height());
			verticalScrollBar()->setSingleStep(Row());
			viewport()->update();
		}

		void Go(int to)
		{
			on = std::clamp(to, 0, std::max(0, static_cast<int>(shown.size()) - 1));
			auto* bar = verticalScrollBar();
			bar->setValue(std::clamp(bar->value(), (on + 1) * Row() - viewport()->height(), on * Row()));
			viewport()->update();
		}

	protected:
		void resizeEvent(QResizeEvent*) override { Update(); }

		void paintEvent(QPaintEvent*) override
		{
			const auto& look = Look::Get();
			QPainter painter(viewport());
			painter.fillRect(viewport()->rect(), look(Color::Panel));
			const int from = verticalScrollBar()->value();
			for (int i = from / Row(); i < static_cast<int>(shown.size()) && i * Row() < from + viewport()->height(); ++i)
			{
				const QRect row(0, i * Row() - from, viewport()->width(), Row());
				if (i == on)
					painter.fillRect(row, look(Color::Selected));
				look.Text(painter, row.adjusted(look.Px(8), 0, -look.Px(8), 0), Q(shown[static_cast<std::size_t>(i)].text), look(i == on ? Color::SelectedText : Color::Text));
			}
		}

		int At(const QMouseEvent& event) const { return (static_cast<int>(event.position().y()) + verticalScrollBar()->value()) / Row(); }

		void mouseMoveEvent(QMouseEvent* event) override
		{
			if (const int at = At(*event); at >= 0 && at < static_cast<int>(shown.size()) && at != on)
			{
				on = at;
				viewport()->update();
			}
		}

		void mouseReleaseEvent(QMouseEvent* event) override
		{
			if (event->button() != Qt::LeftButton || !viewport()->rect().contains(event->position().toPoint()) || At(*event) >= static_cast<int>(shown.size()))
				return;
			on = At(*event);
			list_.Pick();
		}

	private:
		ChoiceList& list_;
	};

	ChoiceList::ChoiceList(QWidget& under, std::vector<Choice> choices, const std::string& now, std::function<void(const std::string&)> picked)
		: QWidget(&under, Qt::Popup), choices_(std::move(choices)), now_(now), picked_(std::move(picked))
	{
		setAttribute(Qt::WA_DeleteOnClose);
		const auto& look = Look::Get();
		auto* layout = new QVBoxLayout(this);
		layout->setContentsMargins(1, 1, 1, 1);
		layout->setSpacing(0);
		search_ = new SearchField(this);
		rows_ = new Rows(*this);
		layout->addWidget(search_);
		layout->addWidget(rows_, 1);
		search_->installEventFilter(this);
		// it goes with the list
		search_->done = nullptr;
		QObject::connect(search_, &QLineEdit::textChanged, this, [this] { Filter(); });
		constexpr int most = 16;
		const int high = std::clamp(static_cast<int>(choices_.size()), 1, most) * Rows::Row() + search_->height() + 2;
		QRect at(under.mapToGlobal(QPoint(0, under.height())), QSize(std::max(under.width(), look.Px(240)), high));
		// over it when there's no room under it
		if (OnScreen(at).top() < at.top())
			at.moveBottom(under.mapToGlobal(QPoint()).y() - 1);
		setGeometry(OnScreen(at));
		Filter();
		show();
		search_->setFocus();
	}

	void ChoiceList::Filter()
	{
		const auto typed = search_->text().trimmed().toStdString();
		const SearchWords words(typed);
		rows_->shown.clear();
		std::vector<Choice> inside;
		bool same = typed.empty();
		for (const auto& choice : choices_)
		{
			same = same || choice.value == typed;
			if (!words.In(choice.text) && !words.In(choice.value))
				continue;
			(Lowered(choice.text).starts_with(Lowered(typed)) ? rows_->shown : inside).push_back(choice);
		}
		std::ranges::move(inside, std::back_inserter(rows_->shown));
		if (!same)
			rows_->shown.push_back({typed, typed});
		rows_->Update();
		const auto now = std::ranges::find(rows_->shown, now_, &Choice::value);
		rows_->Go(typed.empty() && now != rows_->shown.end() ? static_cast<int>(now - rows_->shown.begin()) : 0);
	}

	void ChoiceList::Pick()
	{
		const auto on = static_cast<std::size_t>(rows_->on);
		const auto value = on < rows_->shown.size() ? rows_->shown[on].value : now_;
		// what it changes may be what it's under
		const auto picked = picked_;
		const bool other = value != now_;
		close();
		if (other)
			picked(value);
	}

	bool ChoiceList::eventFilter(QObject* watched, QEvent* event)
	{
		if (event->type() != QEvent::KeyPress)
			return QWidget::eventFilter(watched, event);
		const int page = std::max(1, rows_->viewport()->height() / Rows::Row() - 1);
		switch (static_cast<QKeyEvent*>(event)->key())
		{
		case Qt::Key_Down:
			rows_->Go(rows_->on + 1);
			return true;
		case Qt::Key_Up:
			rows_->Go(rows_->on - 1);
			return true;
		case Qt::Key_PageDown:
			rows_->Go(rows_->on + page);
			return true;
		case Qt::Key_PageUp:
			rows_->Go(rows_->on - page);
			return true;
		case Qt::Key_Return:
		case Qt::Key_Enter:
		case Qt::Key_Tab:
			Pick();
			return true;
		case Qt::Key_Escape:
			close();
			return true;
		default:
			return false;
		}
	}

	void ChoiceList::paintEvent(QPaintEvent*)
	{
		QPainter painter(this);
		painter.fillRect(rect(), Look::Get()(Color::Line));
	}
}
