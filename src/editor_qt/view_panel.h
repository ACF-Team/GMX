#pragma once

#include "editor_qt/logic/fly.h"
#include "editor_qt/logic/view_picture.h"
#include "editor_qt/panel.h"

#include <QElapsedTimer>
#include <QImage>

#include <memory>
#include <optional>

class QScrollArea;
class QTimer;
class QVariantAnimation;

namespace gmx::editor
{
	class PropertyView;

	/// Where a view is drawn, with its name and axes over it, and what moves its camera
	class ViewCanvas : public QWidget
	{
	public:
		ViewCanvas(class ViewPanel& panel);
		~ViewCanvas() override;

		/// The camera changed
		void Go();
		/// Pixels at the right something else covers
		void SetInset(int inset);
		void SetShort(bool isShort) { short_ = isShort; }
		QPaintEngine* paintEngine() const override;
		/// With the game's renderer. to gets the picture too when it isn't null. Whether it should be drawn again soon
		bool Render(QImage* to = nullptr);
		/// What's in it now
		QImage Picture();
		/// A place on the screen
		Pointer From(const QPoint& global, Qt::KeyboardModifiers modifiers) const { return At(mapFromGlobal(QPointF(global)), modifiers); }
		/// Moves with the keys and looks around with the mouse until a click or Enter, or Esc to go back
		void StartFlying();

	protected:
		void paintEvent(QPaintEvent*) override;
		void resizeEvent(QResizeEvent*) override;
		void mousePressEvent(QMouseEvent*) override;
		void mouseDoubleClickEvent(QMouseEvent*) override;
		void mouseMoveEvent(QMouseEvent*) override;
		void mouseReleaseEvent(QMouseEvent*) override;
		void wheelEvent(QWheelEvent*) override;
		void leaveEvent(QEvent*) override;
		void tabletEvent(QTabletEvent*) override;
		void keyPressEvent(QKeyEvent*) override;
		void keyReleaseEvent(QKeyEvent*) override;
		void focusOutEvent(QFocusEvent*) override;

	private:
		enum class Drag
		{
			None,
			Turn,
			Pan,
			Zoom,
			/// The axes, until it's a click
			Axes,
			Click,
		};
		struct Ball
		{
			QPointF at;
			double depth = 0.0;
			int axis = 0;
			bool front = false;
		};

		std::vector<ShapeLine> Grid() const;
		/// For what draws the view
		ViewShapes Shapes();
		/// What handles and an operation draw over it
		void AddTools(ViewShapes& shapes) const;
		Pointer At(const QMouseEvent& event) const;
		Pointer At(const QPointF& at, Qt::KeyboardModifiers modifiers) const;
		/// Starts what a handle under it does
		bool Grab(const Pointer& at);
		/// Whether an operation runs here
		bool Runs() const;
		/// Takes the mouse for one that began, or lets go after it
		void FollowRunning();
		bool Give(OperationInput::Kind kind, const Pointer& at, Qt::MouseButton button = Qt::NoButton, double notches = 0.0);
		void DrawObjects(QPainter& painter) const;
		void DrawGrid(QPainter& painter) const;
		void DrawOverlay(QPainter& painter, const ViewShapes& shapes) const;
		std::vector<Ball> Balls() const;
		QPointF AxesMiddle() const;
		/// Whether they and the buttons under them show
		bool HasAxes() const;
		/// Zoom, pan and perspective, under the axes when there's room
		QRect ToolAt(int i) const;
		int ToolCount() const;
		void Changed();
		/// From the middle, as the camera has it
		QPointF FromMiddle(const QPointF& at) const { return at - QPointF(width() / 2.0, height() / 2.0); }
		void Start(Drag drag, Qt::MouseButton button);
		void EndFlying(bool keep);
		/// Whether it was one of the keys that go somewhere
		bool HoldKey(const QKeyEvent& event, bool held);
		void FlyOn();

		ViewPanel& panel_;
		std::unique_ptr<ViewPicture> picture_;
		/// Since anything changed
		QElapsedTimer still_;
		QImage overlay_;
		unsigned version_ = 0;
		Camera shown_;
		QVariantAnimation* moving_;
		int inset_ = 0;
		bool short_ = false;
		Drag drag_ = Drag::None;
		/// The camera a long zoom goes from, and how far the mouse has gone since
		Camera dragFrom_;
		/// As the mouse moved it, through the ground too
		Camera dragged_;
		bool center_ = false;
		double zoomed_ = 0.0;
		bool menu_ = false;
		/// Too far for a click since the button went down
		bool moved_ = false;
		/// The press was the second of a double click
		bool twice_ = false;
		std::optional<Fly> fly_;
		/// It has the mouse for an operation, which has gone this far round the view's edges
		bool running_ = false;
		QPointF wrapped_;
		QTimer* flying_;
		QElapsedTimer flown_;
		QPointF last_;
		QPointF pressed_;
		int over_ = -1;
		/// Over a handle
		bool hot_ = false;
		/// A pen's, while it's down
		double pressure_ = 1.0;
	};

	/// A view of the map, and its menus
	class ViewPanel : public Panel
	{
	public:
		ViewPanel(Application& app, AreaHost& host, int area, const std::string& state);
		~ViewPanel() override;

		std::string State() const override { return state.Text(); }
		void Tell(Editor::What what) override;
		std::vector<std::string_view> Places() const override;

		ViewCanvas& Canvas() { return *canvas_; }
		/// Shows the last operation's settings
		void SetOperation(bool shown);
		static int HeaderHeight();

		ViewState state;

	protected:
		void resizeEvent(QResizeEvent*) override;
		void enterEvent(QEnterEvent*) override;
		bool eventFilter(QObject* watched, QEvent* event) override;

	private:
		class Header;
		class Operation;

		Mode mode_ = Mode::Object;
		/// The sidebar's before Sculpt Mode
		std::optional<int> sculptTab_;
		ViewCanvas* canvas_;
		Header* header_;
		Operation* operation_;
	};

	/// Over the right edge of the views that fill a rectangle together
	class Sidebar : public QWidget
	{
	public:
		Sidebar(Application& app, AreaHost& host);

		/// top is the view it's at the top of. Stays hidden when that's too small for it
		void Show(ViewPanel& top, const QRect& group);
		/// The View tab is about this one of the views
		void Use(ViewPanel& view);
		std::vector<ViewPanel*> views;

	protected:
		void paintEvent(QPaintEvent*) override;
		void mousePressEvent(QMouseEvent*) override;
		void enterEvent(QEnterEvent*) override;

	private:
		QRect TabAt(int i) const;
		ViewPanel& Used() const;
		void Fill();
		int Width() const;
		void Fit();

		Application& app_;
		ViewPanel* top_ = nullptr;
		/// Compared only, it may be gone
		const ViewPanel* used_ = nullptr;
		/// Whether the tab has anything in it
		bool filled_ = false;
		QRect group_;
		QScrollArea* scroll_;
		PropertyView* view_;
	};
}
