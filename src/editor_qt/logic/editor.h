#pragma once

#include "editor/game_models.h"
#include "editor/session.h"
#include "editor/spatial_index.h"
#include "editor_qt/logic/camera.h"
#include "editor_qt/logic/commands.h"
#include "editor_qt/logic/entity_info.h"
#include "editor_qt/logic/object_tree.h"
#include "editor_qt/logic/operation.h"
#include "editor_qt/logic/proportional.h"
#include "editor_qt/logic/sculpt_settings.h"
#include "editor_qt/logic/select_history.h"
#include "editor_qt/logic/selection.h"
#include "editor_qt/logic/terrain_mode.h"

#include <array>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gmx::editor
{
	class EditMesh;

	enum class Mode
	{
		Object,
		Edit,
		Sculpt,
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
		/// How big what's over it is drawn
		double scale = 1.0;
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
		/// Paths in order, any thread can have them
		std::shared_ptr<const std::vector<std::string>> items = std::make_shared<const std::vector<std::string>>();

		void Set(std::vector<std::string> list) { items = std::make_shared<const std::vector<std::string>>(std::move(list)); }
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

	/// Copies of some objects with ids of their own, in the folders that were copied with them
	struct Copies
	{
		std::vector<Object> objects;
		/// Those that aren't in a copied folder, to select
		IdSet outer;
		/// None when it wasn't copied
		Id active;
	};
	Copies CopiesOf(const std::vector<ObjectPtr>& objects, Id active, const Table& map);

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
			/// The current view's camera and settings, or what an operation shows
			View,
			/// What the browser lists and the entities' descriptions
			Content,
			/// Only materials' pictures that were on their way
			Pictures,
		};
		/// What only the window can do. Null ones can't be run
		struct Window
		{
			std::function<void()> newMap;
			std::function<void()> open;
			std::function<void(const std::filesystem::path&)> openRecent;
			std::function<void()> save;
			std::function<void()> saveAs;
			/// Stops it when it's at it
			std::function<void()> play;
			std::function<void()> compile;
			/// Where the view's camera is, not at the player's start
			std::function<void(bool on)> playAtCamera;
			std::function<bool()> playsAtCamera;
			/// Bigger, and less of it is checked
			std::function<void(bool on)> compileFast;
			std::function<bool()> compilesFast;
			std::function<void()> quit;
			std::function<void()> preferences;
			std::function<void()> aboutQt;
			std::function<void()> fullscreen;
			std::function<void()> newWindow;
			std::function<void(int by)> layout;
			std::function<void()> resetLayout;
			std::function<void()> quadView;
			std::function<void()> toolbar;
			std::function<bool()> hasToolbar;
			/// Of the active object, in the object list
			std::function<void()> rename;
			std::function<void()> showActive;
			std::function<void(bool sideBySide)> splitArea;
			std::function<void()> maximizeArea;
			std::function<void()> closeArea;
			std::function<void()> areaToWindow;
			std::function<void()> fly;
			/// A menu at the mouse in the current view
			std::function<void(const Menu&)> popup;
			/// A file there is. Empty for none. filter is "*.png *.raw"
			std::function<std::filesystem::path(const std::string& title, const std::string& filter)> pickFile;
			/// Something went wrong
			std::function<void(const std::string& text)> say;
			/// How many texels a material's texture has across and down, 0 0 when it isn't there
			std::function<std::pair<int, int>(const std::string& material)> textureSize;
			/// Of one of the browser's models. None when it can't be read
			std::function<std::optional<ModelInfo>(const std::string& model)> modelInfo;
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
		const ObjectTree& Tree() const { return *map_.tree; }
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

		/// Runs an operation: with the mouse from pointer when it wants that, else at once. One that's running is cancelled.
		/// drag: a mouse button is held, and it's done when that lets go
		void Start(OperationPtr operation, bool drag = false);
		/// Null for none
		const Operation* Running() const { return running_ ? running_->operation.get() : nullptr; }
		/// The view it was started in
		const ViewState* RunningIn() const { return running_ ? running_->view : nullptr; }
		/// Gives it to the one that's running. False when it isn't for it
		bool Input(const OperationInput& input);
		void Finish();
		void Cancel();
		/// Shows what the input since the last time did. Call it before the views are drawn
		void UpdateStage();
		/// The last one done, while its settings can still be changed. Null for none
		Operation* Last() const { return last_ ? last_->operation.get() : nullptr; }
		/// It's done again in its own place, with its settings as they are
		void DoAgain(bool again);

		/// An object as the running operation has it. Null for none
		const ObjectPtr& Shown(Id id) const { return running_ && running_->draft ? running_->draft->Find(id) : Map().Objects().Find(id); }
		/// Those the running operation puts in
		std::vector<ObjectPtr> Added() const;
		/// The active object like that, with the mouse too when it moves as one
		ObjectPtr ShownActive() const;
		/// What moves with the mouse as one, and how it's moved. None for nothing
		std::optional<math::Matrix3x4d> Carried() const { return running_ ? running_->carry : std::nullopt; }
		std::vector<ObjectPtr> CarriedObjects() const { return mode == Mode::Edit ? std::vector{Map().Objects().Find(editing_)} : SelectedToChange(); }
		bool IsCarried(const Object& object) const { return mode == Mode::Edit ? object.id == editing_ : IsSelected(object); }
		/// What's selected without folders and what's locked, but with what's in selected folders
		std::vector<ObjectPtr> SelectedToChange() const;
		/// With folders and what's in them, locked ones too
		std::vector<ObjectPtr> SelectedWithInside() const;
		/// Of all that's selected, or in Edit Mode of the parts that are
		Box SelectedBounds() const;

		/// What looks different since the last time it was asked
		struct ShownChanges
		{
			bool all = false;
			bool selection = false;
			std::vector<Id> ids;
			/// All since the map was opened
			std::vector<Id> touched;
		};
		ShownChanges TakeShownChanges() const;
		/// Whether anything a compiled map shows changed since the last time it was asked
		bool TakeCompiledChanged() { return std::exchange(compiledChanged_, false); }
		/// Maps with more objects have only the changed ones drawn by the editor
		static constexpr std::size_t MostLive = 20000;

		void SetGrid(double size);
		void SetSpeed(double speed);

		Selection selection;
		Commands commands;
		Keymap keymap{commands};
		EntityInfos entities;
		std::array<Library, 4> libraries;
		/// Of each library, what the browser has picked for the tools. Empty for none
		std::array<std::string, 4> picked;
		void Pick(std::size_t library, std::string item);
		/// The material tools use
		const std::string& Material() const;
		struct Fgd
		{
			/// Its name, or where it is for one picked by hand
			std::string file;
			/// The addon it's from
			std::string from;
			bool on = true;
			/// Empty for the editor's own
			std::filesystem::path path = {};
		};
		std::vector<Fgd> fgds;
		/// Maps opened and saved, the last one first
		std::vector<std::filesystem::path> recent;
		void AddRecent(const std::filesystem::path& path);
		static constexpr std::size_t MostRecent = 10;
		Window window;
		/// The one the mouse is over, or was last. Null for none
		ViewState* view = nullptr;
		/// In that view
		Pointer pointer;

		Mode mode = Mode::Object;
		void SetMode(Mode to);
		/// The mesh in Edit or Sculpt Mode
		Id Editing() const { return editing_; }
		/// Null for none
		MeshPtr EditedMesh() const;
		/// It with its links, made once for as long as it stays the same. For reading. Null for none
		std::shared_ptr<const EditMesh> EditMeshOf() const;
		/// What's selected in it, as the running operation has it. Null outside Edit Mode
		MeshPartsPtr Parts() const { return running_ && running_->parts ? running_->parts : parts_; }
		/// For the mesh as it is
		void SetParts(MeshParts parts);
		/// Vertices, edges, faces
		int selectMode = 0;
		/// Others picked beside it, as MeshParts::also
		std::uint8_t selectAlso = 0;
		void SetSelectMode(PartKind kind, bool expand = false);
		/// One beside the others, or without it. The last one stays
		void ToggleSelectMode(PartKind kind);
		/// Edit Mode shows and picks what's behind faces
		bool xray = false;
		SculptSettings sculpt;

		/// What dragging in a view does with a tool, by the tool. Null when it's nothing there
		std::map<std::string, std::function<OperationPtr(const Pointer& at)>> toolDrags;
		/// What dragging with Ctrl and the right button does
		std::function<OperationPtr(const Pointer& at)> rightDrag;
		/// A click that wasn't for a tool. camera is what the view shows, which can still be on its way
		std::function<void(const Pointer& at, const Camera& camera)> click;
		/// Clicking, without a drag. True when that was for it
		std::map<std::string, std::function<bool(const Pointer& at)>> toolClicks;
		/// What the sidebar's Tool tab has for a tool in place of the grid
		std::map<std::string, std::function<PropertyPanels()>> toolPanels;
		/// Right clicks, without a drag, before one opens the menu. True when it was for it
		std::vector<std::function<bool(const Pointer& at)>> rightClicks;
		/// What a key makes of the operation that's running, in its place, as G again while moving. Null for nothing
		std::function<OperationPtr(const Operation& running, const Key& key)> another;
		/// Over the views, the last one on top
		std::vector<std::unique_ptr<Handles>> handles;
		std::string tool = "tool.select_box";
		/// Of a face aligned to the world and itself both, whether it was the face that was asked for
		bool alignedToFace = false;
		GroundBrushes ground;
		/// In the active object's materials
		int materialSlot = 0;
		/// Whether faces' textures are justified to all of them together
		bool treatAsOne = true;
		/// Of the active entity, -1 for none
		int pickedOutput = -1;
		/// As the view's header has them
		std::string orientation = "Global";
		std::string pivot = "Bounding Box Center";
		/// The 3D cursor
		math::Vector3d cursor;
		Proportional proportional;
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
		void AddMakeCommands();
		void AddUnusable(const char* place, std::initializer_list<std::array<const char*, 3>> commands);
		void OnEdit(const Edit& edit);
		/// Whether any curve moves the ground
		bool HasRoads() const;
		/// Edit Mode is only for the mesh it was started on
		bool LeavesEditMode();
		void Undo(bool again);
		bool CanUndo(bool again) const;
		/// Ones from before, with nothing told about them to undo
		void PutBackParts(MeshParts parts);
		using SelectionPtr = std::shared_ptr<const Selection>;
		SelectionPtr KeepSelection();
		const std::vector<Id>& SelectedFolders() const;
		/// Each object that which gives true for, changed by fn. Both are called on several threads
		void ChangeEach(std::string_view name, const std::function<bool(const Object&)>& which, const std::function<void(Object&)>& fn);
		void SelectAll(bool invert);
		void Delete(std::string_view name);
		void Copy();
		void Paste();
		void Group();
		void Ungroup();
		void Put(std::string_view name, const std::vector<ObjectPtr>& objects);
		struct RunningOperation
		{
			OperationPtr operation;
			ViewState* view = nullptr;
			Selection before;
			MeshPartsPtr partsBefore;
			/// What it shows, none before the first time
			std::optional<Document::Draft> draft;
			std::optional<math::Matrix3x4d> carry;
			MeshPartsPtr parts;
			/// It's selected other objects
			bool selected = false;
			/// Input came since
			bool stale = false;
		};
		struct LastOperation
		{
			OperationPtr operation;
			Selection before;
			MeshPartsPtr partsBefore;
			/// Whether undo has an edit of it, or only what it selected
			bool edited = false;
			bool selected = false;
		};
		/// Makes its edit, in place of its last one with again. Whether there is one
		bool Keep(LastOperation& operation, bool again);

		LoadedMap map_;
		mutable std::optional<std::size_t> selectedObjects_;
		mutable std::optional<std::vector<Id>> selectedFolders_;
		/// By what their outputs go to. Made when it's asked for, and again after a big edit
		mutable std::optional<std::unordered_map<SharedText, IdSet>> senders_;
		Id editing_;
		MeshPartsPtr parts_;
		mutable MeshPtr linkedMesh_;
		mutable std::shared_ptr<const EditMesh> linked_;
		PartsHistory partsHistory_;
		/// The map's
		std::uint64_t state_ = 0;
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
		std::optional<RunningOperation> running_;
		/// The tool each mode was left with
		std::string objectTool_ = "tool.select_box";
		std::string editTool_ = "tool.select_box";
		void KeepTool();
		std::optional<LastOperation> last_;
		/// Its own edit is being made
		bool keeping_ = false;
		mutable ShownChanges shown_;
		bool compiledChanged_ = false;
	};
}
