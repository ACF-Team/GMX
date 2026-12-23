#pragma once

#include "editor/session.h"
#include "editor/spatial_index.h"
#include "editor_qt/logic/camera.h"
#include "editor_qt/logic/commands.h"
#include "editor_qt/logic/entity_info.h"
#include "editor_qt/logic/object_tree.h"
#include "editor_qt/logic/selection.h"

#include <array>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gmx::editor
{
	enum class Mode
	{
		Object,
		Edit,
	};

	enum class Shading
	{
		Wireframe,
		Solid,
		Textured,
		Lit,
	};

	/// What one view shows
	struct ViewState
	{
		Camera camera;
		Shading shading = Shading::Lit;
		bool sidebar = true;
		/// Item, Tool, View
		int sidebarTab = 0;
		bool overlays = true;
		bool grid = true;
		bool axes = true;
		bool text = true;
		/// In pixels, set by whatever draws it
		int width = 1;
		int height = 1;
		/// The camera is moved there over a moment, not at once
		bool smooth = false;

		std::string Text() const;
		/// The default for text it can't read
		static ViewState Parse(std::string_view text);
	};

	/// What the browser lists
	struct Library
	{
		std::string name;
		std::string icon;
		/// Paths, a folder each up to the first slash
		std::vector<std::string> items;
	};

	/// A map with what's made from it for the window. Any thread can make one and let go of one
	struct LoadedMap
	{
		/// Null for one made up, which has only a document
		std::unique_ptr<Session> session;
		std::unique_ptr<Document> document;
		/// Of a made up one
		std::string name;
		std::unique_ptr<ObjectTree> tree;
		std::unique_ptr<SpatialIndex> places;
		std::size_t objects = 0;
		/// Where a player starts, if there's a place for one
		std::optional<math::Vector3d> start;
		/// Where its views were when it was last open here, the current one first
		std::vector<Camera> cameras;

		/// unsaved is where a map not saved yet has its autosave, empty for nowhere
		static LoadedMap New(const std::filesystem::path& unsaved = {});
		/// One an editor that stopped left there. None when there isn't
		static std::optional<LoadedMap> Recover(const std::filesystem::path& unsaved);
		static LoadedMap From(std::unique_ptr<Document> document, std::string name);
		/// Takes as long as reading it does. As it was last saved with the lock of one that has it open
		static std::expected<LoadedMap, std::string> Read(const std::filesystem::path& path, std::shared_ptr<FileLock> lock = nullptr);

		Document& Map() const { return session ? session->Map() : *document; }

	private:
		void Prepare();
	};

	/// An open map and how it's being worked on. A window shows it and gives it input
	class Editor
	{
	public:
		enum class What
		{
			/// Another map
			Map,
			Objects,
			/// The search or filter of the object list
			Rows,
			Selection,
			/// The tool, mode, grid and the like
			Tools,
			/// The current view's camera and settings
			View,
		};
		/// What only the window can do. Null ones can't be run
		struct Window
		{
			std::function<void()> newMap;
			std::function<void()> open;
			std::function<void(const std::filesystem::path&)> openRecent;
			std::function<void()> save;
			std::function<void()> saveAs;
			std::function<void()> play;
			std::function<void()> quit;
			std::function<void()> preferences;
			std::function<void()> aboutQt;
			std::function<void()> fullscreen;
			std::function<void()> newWindow;
			std::function<void(int by)> layout;
			std::function<void()> resetLayout;
			std::function<void()> quadView;
			std::function<void()> toolbar;
			/// Of the active object, in the object list
			std::function<void()> rename;
			std::function<void()> showActive;
			std::function<void(bool sideBySide)> splitArea;
			std::function<void()> maximizeArea;
			std::function<void()> closeArea;
			std::function<void()> areaToWindow;
			std::function<void()> fly;
		};

		Editor();
		Editor(const Editor&) = delete;
		Editor& operator=(const Editor&) = delete;

		/// Gives back the one that was open, which can take a while to let go of
		LoadedMap Open(LoadedMap map);
		/// Null for a made up map
		Session* File() { return map_.session.get(); }
		const Session* File() const { return map_.session.get(); }
		/// Whether there's anything to save
		bool Changed() const { return map_.session && map_.session->Changed(); }
		std::string Name() const;

		Document& Map() { return map_.Map(); }
		const Document& Map() const { return map_.Map(); }
		ObjectTree& Tree() { return *map_.tree; }
		const SpatialIndex& Places() const { return *map_.places; }

		/// Null for none
		const Object* Active() const;
		/// Itself or a folder it's in
		bool IsHidden(const Object& object) const;
		/// Those with an output that goes to a name, in order of their ids
		std::vector<ObjectPtr> SendersTo(const SharedText& name) const;
		std::size_t ObjectCount() const { return map_.objects; }
		const std::optional<math::Vector3d>& PlayerStart() const { return map_.start; }
		const std::vector<Camera>& LastCameras() const { return map_.cameras; }
		/// Without folders, but with what's in the selected ones
		std::size_t SelectedObjects() const;
		/// Itself or a folder it's in
		bool IsSelected(const Object& object) const;
		/// As many of them as there are up to most, with what's in the selected folders. One can be there twice
		std::vector<ObjectPtr> SomeSelected(std::size_t most) const;

		/// add leaves the others, and takes it out when it's one already
		void Select(Id id, bool add);
		/// A click in a view, from its middle. Again at the same place selects what's behind. add makes a selected object
		/// the active one first, as in Blender
		void Click(const ViewState& in, const Camera& camera, double x, double y, bool add);
		/// Selects what's there before a menu opens, when nothing there is yet
		void ClickForMenu(const ViewState& in, const Camera& camera, double x, double y);
		/// Adds a run of the object list
		void SelectRows(std::size_t from, std::size_t to);
		void Tell(What what);
		void Watch(std::function<void(What)> watcher) { watchers_.push_back(std::move(watcher)); }

		/// An edit, or the one the same drag made made again. Nothing when it's what it was already
		void Change(std::string_view name, bool again, const Document::Fn& fn);
		/// A change to one object
		void ChangeObject(std::string_view name, bool again, Id id, const std::function<void(Object&)>& fn);

		void MoveSelected(const math::Vector3d& by, bool local);
		/// The last move's settings while it can still be changed
		struct Moved
		{
			math::Vector3d by;
			bool local = false;
		};
		const std::optional<Moved>& LastMove() const { return moved_; }
		void MoveAgain(const Moved& moved, bool again);

		void SetGrid(double size);
		void SetSpeed(double speed);

		Selection selection;
		Commands commands;
		Keymap keymap{commands};
		EntityInfos entities;
		std::array<Library, 4> libraries;
		struct Fgd
		{
			std::string file;
			/// The addon it's from
			std::string from;
			bool on = true;
		};
		std::vector<Fgd> fgds;
		/// Maps opened and saved, the last one first
		std::vector<std::filesystem::path> recent;
		void AddRecent(const std::filesystem::path& path);
		static constexpr std::size_t MostRecent = 10;
		Window window;
		/// The one the mouse is over, or was last. Null for none
		ViewState* view = nullptr;

		Mode mode = Mode::Object;
		void SetMode(Mode to);
		/// Vertices, edges, faces
		int selectMode = 0;
		std::string tool = "tool.select_box";
		/// In the active object's materials
		int materialSlot = 0;
		/// Of the active entity, -1 for none
		int pickedOutput = -1;
		/// As the view's header has them
		std::string orientation = "Global";
		std::string pivot = "Bounding Box Center";
		bool snap = true;
		bool textureLock = true;
		double grid = 8.0;
		double speed = 1200.0;
		static constexpr double MinSpeed = 10.0;
		static constexpr double MaxSpeed = 100000.0;

	private:
		void AddCommands();
		void AddViewCommands();
		void AddMeshCommands();
		void AddUnusable(const char* place, std::initializer_list<std::array<const char*, 3>> commands);
		void OnEdit(const Edit& edit);
		/// Edit Mode is only for the mesh it was started on
		bool LeavesEditMode();
		void Undo(bool again);
		using SelectionPtr = std::shared_ptr<const Selection>;
		SelectionPtr KeepSelection();
		const std::vector<Id>& SelectedFolders() const;
		std::vector<ObjectPtr> SelectedWithInside() const;
		/// Each object that which gives true for, changed by fn. Both are called on several threads
		void ChangeEach(std::string_view name, const std::function<bool(const Object&)>& which, const std::function<void(Object&)>& fn);
		void SelectAll(bool invert);
		void Delete(std::string_view name);
		void Copy();
		void Paste();
		void Group();
		void Ungroup();
		void Duplicate();
		void Put(std::string_view name, const std::vector<ObjectPtr>& objects);
		Document::Fn Mover(Moved moved) const;

		LoadedMap map_;
		mutable std::optional<std::size_t> selectedObjects_;
		mutable std::optional<std::vector<Id>> selectedFolders_;
		/// By what their outputs go to. Made when it's asked for, and again after a big edit
		mutable std::optional<std::unordered_map<SharedText, IdSet>> senders_;
		/// The mesh in Edit Mode
		Id editing_;
		struct Clicked
		{
			Camera camera;
			double x = 0.0;
			double y = 0.0;
		};
		std::optional<Clicked> clicked_;
		/// What was selected before and after each edit, by the state the edit leads to, for undo and redo
		std::map<std::uint64_t, SelectionPtr> before_;
		std::map<std::uint64_t, SelectionPtr> after_;
		SelectionPtr kept_;
		std::size_t keptIds_ = 0;
		std::uint64_t lastState_ = 0;
		std::vector<std::function<void(What)>> watchers_;
		std::vector<ObjectPtr> clipboard_;
		/// Whether the drag going on has an edit to make again
		bool changed_ = false;
		bool changing_ = false;
		std::optional<Moved> moved_;
		bool moving_ = false;
	};
}
