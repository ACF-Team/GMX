// Random use of the editor without a window. GMX_EDITOR_FUZZ_SECONDS has it go on for longer, GMX_EDITOR_FUZZ_SEED starts
// at another seed, GMX_EDITOR_FUZZ_IGNORE passes over what's wrong with one of these texts in it, commas between them, and
// GMX_EDITOR_FUZZ_STEPS plays the steps in a file, as they're printed when something's wrong

#include "drawn_sums.h"
#include "random_steps.h"
#include "same_objects.h"
#include "ugly_map.h"

#include "editor/bounds.h"
#include "editor/map_file.h"
#include "editor_qt/logic/menus.h"
#include "editor_qt/logic/pages.h"
#include "editor_qt/logic/view_picture.h"

#include <gtest/gtest.h>

#include <bit>
#include <filesystem>
#include <fstream>
#include <set>
#include <unordered_map>

namespace gmx::editor
{
	namespace
	{
		namespace fs = std::filesystem;
		using hammermesh::MeshData;
		using math::Vector3d;
		using steps::Dice;
		using steps::NumberWord;
		using steps::Steps;
		using steps::TextWord;
		using steps::Words;
		using steps::Wrong;
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;

		void Expect(bool right, const std::string& what)
		{
			if (!right)
				throw Wrong(what);
		}

		bool Finite(double value) { return std::isfinite(value); }
		bool Finite(const Vector3d& at) { return Finite(at.x) && Finite(at.y) && Finite(at.z); }

		constexpr MarkColors Colors{1, 2, 3, 4, 5, 6, {7, 8, 9}};

		/// A number of all that's in an object
		class Print
		{
		public:
			explicit Print(const Object& object)
			{
				Add(std::hash<std::string>()(object.name.Str()));
				for (const auto* at : {&object.placement.origin, &object.placement.angles, &object.placement.scale})
				{
					for (std::size_t axis = 0; axis < 3; ++axis)
						Add(std::bit_cast<std::uint64_t>((*at)[axis]));
				}
				const auto* mesh = std::get_if<MeshPtr>(&object.shape);
				if (!mesh || !*mesh)
					return;
				Add((*mesh)->positions);
				Add((*mesh)->edges);
				Add((*mesh)->faceFirst);
				Add((*mesh)->faceSize);
				Add((*mesh)->cornerVerts);
				Add((*mesh)->uvs);
				Add((*mesh)->colours);
				Add((*mesh)->faceMaterials);
				Add((*mesh)->hiddenFaces);
			}
			std::uint64_t Value() const { return value_; }

		private:
			void Add(std::uint64_t value)
			{
				value_ = (value_ ^ value) * 0x9e3779b97f4a7c15u;
				value_ ^= value_ >> 29;
			}
			template <class T>
			void Add(const hammermesh::Array<T>& values)
			{
				Add(values.size());
				for (std::size_t i = 0; i < values.size(); ++i)
				{
					unsigned char bytes[(sizeof(T) + 7) / 8 * 8] = {};
					std::memcpy(bytes, &values[i], sizeof(T));
					for (std::size_t at = 0; at < sizeof(bytes); at += 8)
					{
						std::uint64_t part;
						std::memcpy(&part, bytes + at, 8);
						Add(part);
					}
				}
			}

			std::uint64_t value_ = 1;
		};

		/// As files have it: corners in order, and the edges faces have before the loose ones
		Object AsSaved(Object object)
		{
			if (auto* mesh = std::get_if<MeshPtr>(&object.shape))
			{
				auto saved = **mesh;
				std::vector<bool> used(saved.EdgeCount());
				for (std::uint32_t f = 0; f < saved.FaceCount(); ++f)
				{
					for (auto c = saved.FaceStart(f); c < saved.FaceStart(f) + saved.FaceSize(f); ++c)
						used[saved.cornerEdges[c]] = true;
				}
				std::vector<std::pair<std::uint32_t, std::uint32_t>> loose;
				for (std::uint32_t e = 0; e < used.size(); ++e)
				{
					if (!used[e])
						loose.push_back(std::minmax({saved.edges[e].a, saved.edges[e].b}));
				}
				std::ranges::sort(loose);
				hammermesh::CompactCorners(saved);
				hammermesh::RebuildEdges(saved);
				for (const auto& [a, b] : loose)
					saved.edges.push_back({a, b});
				*mesh = std::make_shared<const MeshData>(std::move(saved));
			}
			return object;
		}

		/// Every edge has a face on its other side too
		bool IsClosed(const MeshData& mesh)
		{
			std::vector<std::uint32_t> faces(mesh.EdgeCount());
			for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
			{
				for (auto c = mesh.FaceStart(f); c < mesh.FaceStart(f) + mesh.FaceSize(f); ++c)
					++faces[mesh.cornerEdges[c]];
			}
			return std::ranges::all_of(faces, [](std::uint32_t count) { return count % 2 == 0; });
		}

		void CheckMesh(const MeshData& mesh, const std::string& name)
		{
			const auto expect = [&](bool right, const std::string& what) { Expect(right, "mesh: " + name + ", " + what); };
			const auto vertices = mesh.VertexCount(), corners = mesh.CornerCount(), edges = mesh.EdgeCount(), faces = mesh.FaceCount();
			expect(mesh.faceSize.size() == faces, "faceSize isn't as long as faceFirst");
			expect(mesh.cornerEdges.size() == corners, "cornerEdges isn't as long as cornerVerts");
			const auto fits = [&](const auto& array, std::size_t count, const char* what) { expect(array.empty() || array.size() == count, std::string(what) + " don't fit"); };
			fits(mesh.colours, vertices, "colours");
			fits(mesh.blends, vertices, "blends");
			fits(mesh.hiddenVertices, vertices, "hiddenVertices");
			fits(mesh.faceMaterials, faces, "faceMaterials");
			fits(mesh.faceMappings, faces, "faceMappings");
			fits(mesh.lightmapScales, faces, "lightmapScales");
			fits(mesh.smoothingGroups, faces, "smoothingGroups");
			fits(mesh.hiddenFaces, faces, "hiddenFaces");
			fits(mesh.uvs, corners, "uvs");
			for (const auto& group : mesh.groups)
				fits(group.weights, vertices, "weights");
			for (std::uint32_t v = 0; v < vertices; ++v)
				Expect(Finite(mesh.positions[v].x) && Finite(mesh.positions[v].y) && Finite(mesh.positions[v].z), "number: a vertex of " + name);
			for (std::uint32_t e = 0; e < edges; ++e)
				expect(mesh.edges[e].a < vertices && mesh.edges[e].b < vertices, "an edge's vertex isn't there");
			for (std::uint32_t f = 0; f < faces; ++f)
			{
				const auto first = mesh.FaceStart(f), count = mesh.FaceSize(f);
				expect(first <= corners && count <= corners - first, "a face's corners aren't there");
				expect(mesh.Material(f) < std::max<std::size_t>(1, mesh.materials.size()), "a face's material isn't there");
				const auto& mapping = mesh.Mapping(f);
				for (int i = 0; i < 4; ++i)
					Expect(Finite(mapping.uAxis[i]) && Finite(mapping.vAxis[i]), "number: a mapping of " + name);
				Expect(Finite(mapping.scale[0]) && Finite(mapping.scale[1]) && Finite(mapping.rotation), "number: a mapping of " + name);
				for (std::uint32_t c = 0; c < count; ++c)
				{
					const auto a = mesh.cornerVerts[first + c], b = mesh.cornerVerts[first + (c + 1) % count];
					expect(a < vertices && b < vertices && mesh.cornerEdges[first + c] < edges, "a corner's vertex or edge isn't there");
					const auto& edge = mesh.edges[mesh.cornerEdges[first + c]];
					expect((edge.a == a && edge.b == b) || (edge.a == b && edge.b == a), "a corner has another's edge");
					const auto uv = mesh.Uv(first + c);
					Expect(Finite(uv.u) && Finite(uv.v), "number: a uv of " + name);
				}
			}
			const auto opened = EditMesh::From(mesh, Threads::One);
			expect(opened.LeftOut() == 0, "a face that can't be");
			expect(opened.EdgeCount() == edges, "an edge is there twice or missing");
			const auto wrong = opened.Check();
			expect(wrong.empty(), wrong);
		}

		/// What a cancelled operation has to leave
		struct Left
		{
			std::uint64_t state = 0;
			std::vector<Id> selected;
			Id active;
			std::optional<MeshParts> parts;
			Mode mode = Mode::Object;
			int selectMode = 0;
			std::string tool;
			const Edit* undo = nullptr;
			const Edit* redo = nullptr;

			explicit Left(const Editor& editor)
				: state(editor.Map().State()), active(editor.selection.Active()), mode(editor.mode), selectMode(editor.selectMode), tool(editor.tool), undo(editor.Map().NextUndo()), redo(editor.Map().NextRedo())
			{
				for (const auto id : editor.selection.Ids())
					selected.push_back(id);
				std::ranges::sort(selected);
				if (const auto now = editor.Parts())
					parts = *now;
			}
		};

		/// What has undo or redo as its steps: the map, and what's selected of the edited mesh
		struct Point
		{
			Table objects;
			std::uint64_t state = 0;
			bool changed = false;
			Mode mode = Mode::Object;
			MeshPartsPtr parts;

			explicit Point(const Editor& editor) : objects(editor.Map().Objects()), state(editor.Map().State()), changed(editor.Changed()), mode(editor.mode), parts(editor.Parts()) {}
			bool HasMap(const Editor& editor) const
			{
				if (state != editor.Map().State() || changed != editor.Changed())
					return false;
				for (std::size_t bucket = 0; bucket < Table::BucketCount; ++bucket)
				{
					if (!objects.Same(editor.Map().Objects(), bucket))
						return false;
				}
				return true;
			}
		};

		/// In the name of a command or tool a closed mesh can have a hole after. Any other leaves it closed
		constexpr std::string_view Opens[] = {"delete", "collapse", "split", "separate", "duplicate", "extrude_vertices", "extrude_edges", "merge", "fill", "make_face", "poly_build", "dissolve", "rip", "join", "paste", "cut", "undo", "add.plane", "tie"};

		constexpr const char* Orientations[] = {"Global", "Local", "Normal", "View"};
		constexpr const char* Pivots[] = {"Bounding Box Center", "3D Cursor", "Individual Origins", "Median Point", "Active Element"};
		const std::string Texts[] = {"", "door", "a \"quoted\" name\n\\", "\xC3\xA9\xE2\x82\xAC", "1e999", "nan", "-0", "255 0 0", std::string(3000, 'x'), "tools/toolsnodraw"};

		/// An editor that's used a step at a time, and looked at after each
		class World
		{
		public:
			World()
			{
				Id::Repeat(1);
				folder_ = fs::temp_directory_path() / ("gmx_editor_fuzz_" + std::to_string(std::random_device()()) + std::to_string(++worlds_));
				live_.SetColors(Colors);
				for (auto& view : views_)
				{
					view.width = 1200;
					view.height = 800;
				}
				views_[1].camera.LookFrom(Viewpoint::Front);
				views_[1].camera.orthographic = true;
				editor.view = views_;
				editor.pointer = {views_, 0.0, 0.0};
			}
			~World()
			{
				editor.Open(LoadedMap::New());
				Id::Repeat(0);
				std::error_code ignored;
				fs::remove_all(folder_, ignored);
			}

			/// Something a person could do there and then
			std::string Next(Dice& dice)
			{
				if (editor.Running())
					return NextRunning(dice);
				if (editor.Map().Objects().Size() > 600 || MostFaces() > 2500)
					return "map ugly";
				struct Way
				{
					int often;
					std::string (World::*step)(Dice&);
				};
				static constexpr Way ways[] = {{30, &World::NextCommand}, {8, &World::NextKey}, {16, &World::NextSelect}, {16, &World::NextMouse}, {10, &World::NextLast}, {8, &World::NextField}, {10, &World::NextUndo},
					{3, &World::NextView}, {3, &World::NextFile}, {2, &World::NextChoice}};
				for (;;)
				{
					int which = static_cast<int>(dice.Below(106));
					const auto* way = ways;
					for (; which >= way->often; ++way)
						which -= way->often;
					if (auto step = (this->*way->step)(dice); !step.empty())
						return step;
				}
			}

			void Do(const std::string& step)
			{
				const Words words(step);
				const auto what = words.At(0);
				const auto* running = editor.Running();
				const auto before = editor.Map().Objects();
				const Left left(editor);
				const auto start = steps::detail::Now();
				if (what == "map")
					OpenMap(words.At(1), words.Count(2));
				else if (what == "run")
					Run(words.At(1));
				else if (what == "key" || what == "keyup")
					PressKey(words.From(1), what == "keyup");
				else if (what == "move" || what == "press" || what == "release" || what == "wheel" || what == "click" || what == "drag")
					Mouse(what, words);
				else if (what == "last")
					SetIn(words, 1, [&] { return LastOperation(editor); });
				else if (what == "view")
					editor.view = &views_[words.Count(1) % 2];
				else if (what == "size")
				{
					editor.view->width = std::max(1, static_cast<int>(words.Number(1)));
					editor.view->height = std::max(1, static_cast<int>(words.Number(2)));
					editor.Tell(Editor::What::View);
				}
				else if (what == "undo" || what == "redo")
					UndoSome(what, words.Count(1));
				else if (!running && !DoStill(what, words))
					throw Wrong("step: there's no " + what);
				if (editor.Running() && !words.Has("late"))
					editor.UpdateStage();
				if (const auto took = steps::detail::Now() - start; took >= slowest.first)
					slowest = {took, step};
				Ended(running, left);
				Check(before);
			}

			void End()
			{
				const auto before = editor.Map().Objects();
				const auto* running = editor.Running();
				const Left left(editor);
				editor.Cancel();
				Ended(running, left);
				Check(before);
			}

			Editor editor;
			/// Milliseconds, over all of them
			static inline std::pair<std::int64_t, std::string> slowest;

		private:
			// Choosing

			std::string At(Dice& dice)
			{
				const double wide = editor.view->width * 0.5, tall = editor.view->height * 0.5;
				if (const auto* active = editor.Active(); active && dice.Chance(0.5))
				{
					const auto box = editor.Places().BoundsOf(active->id);
					const auto seen = editor.view->camera.See(box.Empty() ? active->placement.origin : box.Centre(), editor.view->height);
					if (seen.depth > 0.0 && std::abs(seen.x) < wide && std::abs(seen.y) < tall)
						return NumberWord(std::round(seen.x + dice.Between(-60, 60))) + " " + NumberWord(std::round(seen.y + dice.Between(-60, 60)));
				}
				return NumberWord(std::round(dice.Between(-wide, wide))) + " " + NumberWord(std::round(dice.Between(-tall, tall)));
			}
			static std::string Held(Dice& dice)
			{
				std::string held;
				for (const auto& [key, often] : {std::pair{" ctrl", 0.15}, {" shift", 0.15}, {" alt", 0.05}})
					held += dice.Chance(often) ? key : "";
				return held;
			}

			std::string NextRunning(Dice& dice)
			{
				const auto roll = dice.Below(100);
				if (roll < 50)
				{
					auto step = "move " + At(dice);
					step += Held(dice);
					return step + (dice.Chance(0.2) ? " late" : "");
				}
				if (roll < 75)
				{
					static constexpr const char* keys[] = {"X", "Y", "Z", "Shift X", "Shift Y", "Shift Z", "0", "1", "2", "4", "5", "9", ".", "-", "Backspace", "Tab", "/", "*", "=", "Numpad 3", "Numpad .", "Page Up", "Page Down"};
					if (dice.Chance(0.7))
						return std::string("key ") + dice.Of(keys);
					static constexpr const char* held[] = {"", "", "", "Shift ", "Ctrl ", "Alt "};
					const std::string with = dice.Of(held);
					return "key " + with + static_cast<char>('A' + dice.Below(26));
				}
				if (roll < 80)
				{
					auto step = "wheel " + At(dice);
					return step + (dice.Chance(0.5) ? " 1" : " -1");
				}
				if (roll < 90)
				{
					if (drag_)
						return "release " + At(dice) + " left";
					if (dice.Chance(0.5))
						return "press " + At(dice) + " left";
					return dice.Chance(0.5) ? "key Enter" : "key Space";
				}
				if (roll < 96)
					return dice.Chance(0.5) ? "key Esc" : "press " + At(dice) + " right";
				return roll < 99 ? "undo 1" : "map ugly";
			}

			std::string NextCommand(Dice& dice)
			{
				std::vector<const Command*> can;
				for (const auto& command : editor.commands.All())
				{
					if (!command.run || !editor.commands.CanRun(command.id))
						continue;
					const bool rare = command.id.starts_with("view.") || command.id.starts_with("grid.") || command.place == "Window";
					can.insert(can.end(), rare ? 1 : 8, &command);
				}
				return can.empty() ? std::string() : "run " + dice.Of(can)->id;
			}

			std::string NextKey(Dice& dice)
			{
				const auto& keys = editor.keymap.Of(dice.Of(editor.commands.All()).id);
				return keys.empty() ? std::string() : "key " + dice.Of(keys).Text();
			}

			std::string NextSelect(Dice& dice)
			{
				if (editor.Parts() && dice.Chance(0.8))
				{
					constexpr double parts[] = {0.02, 0.1, 0.3, 0.7, 1.0};
					auto step = "parts " + std::to_string(dice.Below(1000));
					step += " " + NumberWord(dice.Of(parts));
					return step + (dice.Chance(0.5) ? " " + std::to_string(dice.Below(3)) : "");
				}
				if (dice.Chance(0.05))
					return "sculpt";
				if (dice.Chance(0.1))
				{
					auto step = "rows " + std::to_string(dice.Below(40));
					return step + " " + std::to_string(dice.Below(40));
				}
				auto step = "select " + std::to_string(dice.Below(1000));
				return step + (dice.Chance(0.4) ? " add" : "");
			}

			std::string NextMouse(Dice& dice)
			{
				if (dice.Chance(0.2))
				{
					std::vector<std::string> tools;
					for (const auto& group : Tools(editor.mode))
						std::ranges::copy_if(group, std::back_inserter(tools), [&](const std::string& tool) { return editor.commands.CanRun(tool); });
					return tools.empty() ? std::string() : "run " + dice.Of(tools);
				}
				const auto roll = dice.Below(10);
				auto step = (roll < 2 ? "move " : roll < 6 ? "click " : "drag ") + At(dice);
				return step + Held(dice);
			}

			static std::string ValueOf(Dice& dice, const Property& property)
			{
				switch (property.kind)
				{
				case Property::Kind::Number:
				{
					const auto* now = std::get_if<double>(&property.value);
					double to = now ? *now : 0.0;
					const auto roll = dice.Below(20);
					constexpr double usual[] = {0.0, 1.0, -1.0, 0.5, 2.0, 8.0, 64.0, 90.0, -45.0, 1000.0, 0.001};
					if (roll < 10)
						to += property.step * std::round(dice.Between(-8, 8));
					else if (roll < 18)
						to = dice.Of(usual);
					else if (property.decimals == 0)
						to = 64.0;
					else
						to = dice.Chance(0.5) ? std::min(property.max, 1.0e300) : std::max(property.min, -1.0e300);
					return "n" + NumberWord(std::clamp(to, property.min, property.max));
				}
				case Property::Kind::Check:
					return dice.Chance(0.5) ? "b1" : "b0";
				case Property::Kind::Choice:
				case Property::Kind::Buttons:
					return property.choices.empty() ? std::string() : TextWord(dice.Of(property.choices).value);
				case Property::Kind::Color:
				{
					std::string color;
					for (int i = 0; i < 3; ++i)
						color += (i ? " " : "") + std::to_string(dice.Below(256));
					return TextWord(color);
				}
				default:
					return TextWord(dice.Of(Texts));
				}
			}

			static std::string FieldIn(Dice& dice, const std::vector<PropertyRow>& rows)
			{
				std::vector<std::pair<std::size_t, std::size_t>> fields;
				for (std::size_t r = 0; r < rows.size(); ++r)
				{
					for (std::size_t f = 0; f < rows[r].fields.size(); ++f)
					{
						if (rows[r].fields[f].set)
							fields.emplace_back(r, f);
					}
				}
				if (fields.empty())
					return {};
				const auto [row, field] = dice.Of(fields);
				const auto value = ValueOf(dice, rows[row].fields[field]);
				return value.empty() ? value : std::to_string(row) + " " + std::to_string(field) + " " + value + (dice.Chance(0.3) ? " again" : "");
			}

			std::string NextLast(Dice& dice)
			{
				const auto panel = LastOperation(editor);
				if (!panel)
					return {};
				if (dice.Chance(0.15))
					return "again";
				const auto field = FieldIn(dice, panel->rows);
				return field.empty() ? field : "last " + field;
			}

			std::string NextField(Dice& dice)
			{
				const auto tab = dice.Below(7), which = dice.Below(4);
				const auto panel = PanelAt(tab, which);
				if (!panel)
					return {};
				const auto place = std::to_string(tab) + " " + std::to_string(which) + " ";
				if (panel->add && dice.Chance(0.3))
					return "add " + place;
				for (std::size_t r = 0; r < panel->rows.size(); ++r)
				{
					const auto& row = panel->rows[r];
					if (row.pick && !row.lines.empty() && dice.Chance(0.5))
						return "pick " + place + std::to_string(r) + " " + std::to_string(dice.Below(row.lines.size()));
				}
				const auto field = FieldIn(dice, panel->rows);
				return field.empty() ? field : "field " + place + field;
			}

			std::string NextUndo(Dice& dice)
			{
				const std::string step = dice.Chance(0.6) ? "undo " : "redo ";
				const auto most = dice.Chance(0.3) ? 30 : 3;
				return step + std::to_string(1 + dice.Below(static_cast<std::uint64_t>(most)));
			}

			std::string NextView(Dice& dice)
			{
				const auto roll = dice.Below(4);
				if (roll == 0)
					return "view " + std::to_string(dice.Below(2));
				if (roll == 1)
				{
					constexpr int sizes[] = {1, 40, 300, 800, 2000};
					auto step = "size " + std::to_string(dice.Of(sizes));
					return step + " " + std::to_string(dice.Of(sizes));
				}
				Camera camera;
				if (const auto* active = editor.Active())
					camera.target = active->placement.origin;
				camera.distance = std::round(std::pow(10.0, dice.Between(1.0, 5.0)));
				camera.pitch = std::round(dice.Between(-90, 90));
				camera.yaw = std::round(dice.Between(-180, 180));
				camera.orthographic = dice.Chance(0.4);
				return "camera " + camera.Text();
			}

			std::string NextFile(Dice& dice)
			{
				constexpr const char* files[] = {"save", "save", "reopen", "crash", "crash", "map ugly", "map small", "map street", "map empty"};
				return dice.Of(files);
			}

			std::string NextChoice(Dice& dice)
			{
				const auto roll = dice.Below(5);
				if (roll == 0)
					return std::string("orientation ") + dice.Of(Orientations);
				if (roll == 1)
					return std::string("pivot ") + dice.Of(Pivots);
				if (roll == 2)
				{
					constexpr const char* searches[] = {"", "", "o", "door", "nothing like it"};
					return "search " + TextWord(dice.Of(searches));
				}
				auto step = "open " + std::to_string(dice.Below(1000));
				step += dice.Chance(0.7) ? " on" : "";
				return step + (dice.Chance(0.3) ? " inside" : "");
			}

			// Doing

			/// What nobody can do while an operation runs. False for a step there isn't
			bool DoStill(const std::string& what, const Words& words)
			{
				if (what == "select")
				{
					if (const auto ids = Ids(); !ids.empty())
						editor.Select(ids[words.Count(1) % ids.size()], words.Has("add"));
				}
				else if (what == "rows")
				{
					if (const auto count = editor.Tree().RowCount())
						editor.SelectRows(words.Count(1) % count, words.Count(2) % count);
				}
				else if (what == "parts")
					SelectParts(words);
				else if (what == "sculpt")
				{
					if (editor.Active() && std::holds_alternative<MeshPtr>(editor.Active()->shape))
						editor.SetMode(Mode::Sculpt);
				}
				else if (what == "again")
					Again();
				else if (what == "field")
					SetIn(words, 3, [&] { return PanelAt(words.Count(1), words.Count(2)); });
				else if (what == "add")
				{
					if (const auto panel = PanelAt(words.Count(1), words.Count(2)); panel && panel->add)
						panel->add();
				}
				else if (what == "pick")
				{
					const auto panel = PanelAt(words.Count(1), words.Count(2));
					if (!panel || words.Count(3) >= panel->rows.size())
						return true;
					if (const auto& row = panel->rows[words.Count(3)]; row.pick && words.Count(4) < row.lines.size())
						row.pick(static_cast<int>(words.Count(4)));
				}
				else if (what == "save")
					Save();
				else if (what == "reopen")
					Reopen();
				else if (what == "crash")
					Crash();
				else if (what == "camera")
				{
					if (const auto camera = Camera::Parse(words.From(1)))
						editor.view->camera = *camera;
					editor.Tell(Editor::What::View);
				}
				else if (what == "orientation" || what == "pivot")
				{
					(what == "pivot" ? editor.pivot : editor.orientation) = words.From(1);
					editor.Tell(Editor::What::Tools);
				}
				else if (what == "search")
					editor.Tree().Search(steps::TextOfWord(words.At(1)));
				else if (what == "open")
				{
					if (const auto ids = Ids(); !ids.empty())
						editor.Tree().SetOpen(ids[words.Count(1) % ids.size()], words.Has("on"), words.Has("inside"));
				}
				else
					return false;
				return true;
			}

			void Run(const std::string& command)
			{
				if (command == "edit.undo" || command == "edit.redo")
					return UndoSome(command.substr(5), 1);
				from_ = command;
				kind_ = editor.selectMode;
				editor.commands.Run(command);
			}

			void OpenMap(const std::string& which, std::size_t mesh)
			{
				from_ = "undo";
				states_.clear();
				if (which == "street")
					return OpenSample(editor);
				if (which == "ugly")
				{
					editor.Open(LoadedMap::From(std::make_unique<Document>(UglyMap()), "ugly"));
					return;
				}
				editor.Open(LoadedMap::New());
				if (which == "empty")
					return;
				// one of the ugly ones beside a box, or three boxes
				const bool one = which == "mesh";
				editor.Map().Do("Add", [&](Document::Draft& draft) {
					for (int i = 0; i < (one ? 2 : 3); ++i)
					{
						Object object;
						object.name = "box " + std::to_string(i);
						object.placement.origin = {i * 128.0, 0, 0};
						object.shape = BoxMesh({-32, -32, -32}, {32, 32, 32}, {"dev/dev_measuregeneric01"});
						if (one && i == 1)
						{
							auto [name, ugly] = UglyMeshes().at(mesh);
							object.name = name;
							object.shape = std::make_shared<const MeshData>(std::move(ugly));
						}
						added_ = object.id = Id::New();
						draft.Put(std::move(object));
					}
				});
				if (one)
					editor.Select(added_, false);
			}

			std::vector<Id> Ids() const
			{
				std::vector<Id> ids;
				editor.Map().Objects().ForEach([&](const ObjectPtr& object) { ids.push_back(object->id); });
				return ids;
			}

			std::uint32_t MostFaces() const
			{
				std::uint32_t most = 0;
				editor.Map().Objects().ForEach([&](const ObjectPtr& object) {
					if (const auto* mesh = std::get_if<MeshPtr>(&object->shape); mesh && *mesh)
						most = std::max(most, (*mesh)->FaceCount());
				});
				return most;
			}

			void Give(Kind kind, Pointer at, Button button = Button::None, double notches = 0.0)
			{
				OperationInput input;
				input.kind = kind;
				at.view = editor.RunningIn();
				input.at = at;
				input.button = button;
				input.notches = notches;
				editor.Input(input);
			}

			// as Application::PressKey
			void PressKey(const std::string& text, bool up)
			{
				const auto key = Key::Parse(text);
				if (!key)
					return;
				if (editor.Running())
				{
					OperationInput input;
					input.kind = up ? Kind::KeyUp : Kind::Key;
					input.at = editor.pointer;
					input.at.ctrl = key->ctrl;
					input.at.shift = key->shift;
					input.at.alt = key->alt;
					input.key = *key;
					editor.Input(input);
					return;
				}
				const bool sculpts = editor.mode == Mode::Sculpt;
				const std::string_view places[] = {sculpts ? "Sculpt" : "3D View", sculpts ? "3D View" : editor.mode == Mode::Edit ? "Mesh" : "Object Mode", "Window"};
				if (const auto* command = up ? nullptr : editor.keymap.Find(*key, places))
					Run(command->id);
			}

			// as ViewCanvas gives them
			void Mouse(const std::string& what, const Words& words)
			{
				const Pointer at{editor.view, words.Number(1), words.Number(2), words.Has("ctrl"), words.Has("shift"), words.Has("alt")};
				if (editor.Running())
				{
					const auto button = words.Has("right") ? Button::Right : words.Has("middle") ? Button::Middle : Button::Left;
					if (what == "move")
						Give(Kind::Move, at);
					else if (what == "wheel")
						Give(Kind::Wheel, at, Button::None, words.Number(3));
					else if (what != "release")
						Give(Kind::Press, at, button);
					if (what == "release" || what == "click")
						Give(Kind::Release, at, button);
					return;
				}
				editor.pointer = at;
				if (what == "move")
				{
					for (const auto& handles : editor.handles)
						handles->Hover(editor, at);
				}
				else if (what == "drag")
				{
					from_ = editor.tool;
					OperationPtr operation;
					for (auto handles = editor.handles.rbegin(); !operation && editor.view->overlays && handles != editor.handles.rend(); ++handles)
						operation = (*handles)->Grab(editor, at);
					if (const auto tool = editor.toolDrags.find(editor.tool); !operation && tool != editor.toolDrags.end() && tool->second)
						operation = tool->second(at);
					editor.Start(std::move(operation), true);
					drag_ = editor.Running() != nullptr;
				}
				else if (what == "click")
				{
					from_ = editor.tool;
					const auto tool = editor.toolClicks.find(editor.tool);
					if (tool == editor.toolClicks.end() || !tool->second || !tool->second(at))
						editor.Click(*editor.view, editor.view->camera, at.x, at.y, at.shift);
				}
			}

			void SelectParts(const Words& words)
			{
				const auto parts = editor.Parts();
				if (!parts)
					return;
				const auto& mesh = *editor.EditedMesh();
				auto to = words.Size() > 3 ? MeshParts::Of(mesh, static_cast<PartKind>(words.Count(3) % 3)) : *parts;
				Dice dice(words.Count(1));
				for (auto& flag : to.Own())
					flag = dice.Chance(words.Number(2));
				to.active = MeshParts::None;
				to.Follow(mesh);
				if (const auto first = std::ranges::find(to.Own(), 1); first != to.Own().end())
					to.active = static_cast<std::uint32_t>(first - to.Own().begin());
				const Point before(editor);
				editor.SetParts(std::move(to));
				Expect(before.HasMap(editor), "parts: selecting them changes the map");
			}

			/// 0 to 3 are Properties' tabs with the rows at the top first, 4 to 6 the sidebar's
			std::optional<PropertyPanel> PanelAt(std::size_t tab, std::size_t which)
			{
				PropertyPanels panels;
				if (tab >= 4)
					panels = SidebarPanels(editor, *editor.view, static_cast<int>(std::min<std::size_t>(tab, 6)) - 4);
				else if (const auto tabs = TabsFor(editor); tab < tabs.size())
				{
					auto page = PageFor(editor, tabs[tab].tab);
					panels = std::move(page.panels);
					panels.insert(panels.begin(), PropertyPanel{"", std::move(page.top), true, nullptr, nullptr});
				}
				if (which >= panels.size())
					return std::nullopt;
				if (panels[which].fill)
					panels[which].rows = panels[which].fill();
				return std::move(panels[which]);
			}

			template <class Fn>
			void SetIn(const Words& words, std::size_t first, Fn&& panelNow)
			{
				if (editor.Running())
					return;
				// one drag is several of them
				for (int times = 0; times < (words.Has("again") ? 3 : 1); ++times)
				{
					const auto panel = panelNow();
					const auto row = words.Count(first), field = words.Count(first + 1);
					if (!panel || row >= panel->rows.size() || field >= panel->rows[row].fields.size())
						return;
					const auto& property = panel->rows[row].fields[field];
					const auto word = words.At(first + 2);
					const bool number = property.kind == Property::Kind::Number, check = property.kind == Property::Kind::Check;
					if (!property.set || word.empty() || number != (word[0] == 'n') || check != (word[0] == 'b'))
						return;
					if (number)
						property.set(std::clamp(std::strtod(word.c_str() + 1, nullptr) + times * property.step, property.min, property.max), times > 0);
					else if (times == 0)
						property.set(check ? Value{word == "b1"} : property.kind == Property::Kind::Button ? Value{} : Value{steps::TextOfWord(word)}, false);
				}
			}

			/// Its settings as they are make the same thing
			void Again()
			{
				if (!editor.Last())
					return;
				const auto before = editor.Map().Objects();
				const auto name = editor.Last()->Name();
				editor.DoAgain(false);
				const auto& after = editor.Map().Objects();
				Expect(before.Size() == after.Size(), "again: " + name + " makes another number of objects");
				before.ForEach([&](const ObjectPtr& object) {
					// new ones have another id
					const auto& now = after.Find(object->id);
					Expect(!now || now == object || Same(*now, *object), "again: " + name + " makes something else of " + object->name.Str());
				});
			}

			/// Each one is done back again too, which has to give the very same
			void UndoSome(const std::string& what, std::size_t times)
			{
				from_ = "undo";
				const std::string other = what == "undo" ? "edit.redo" : "edit.undo";
				for (; times > 0 && editor.commands.CanRun("edit." + what); --times)
				{
					editor.Cancel();
					const Point before(editor);
					if (!editor.commands.Run("edit." + what))
						break;
					CheckState();
					const Point after(editor);
					if (after.state == before.state)
						Expect(before.HasMap(editor), "undo: the same state is another map");
					Expect(editor.commands.Run(other), "undo: there's no way back");
					Expect(before.HasMap(editor), "undo: " + what + " and back is another map");
					const bool parts = before.mode == Mode::Edit && after.mode == Mode::Edit && editor.mode == Mode::Edit;
					Expect(!parts || *before.parts == *editor.Parts(), "undo: " + what + " and back has other parts selected");
					Expect(editor.commands.Run("edit." + what), "undo: it goes only once");
					Expect(after.HasMap(editor), "undo: " + what + " again is another map");
					Expect(!parts || *after.parts == *editor.Parts(), "undo: " + what + " again has other parts selected");
				}
				editor.Map().Objects().ForEach([&](const ObjectPtr& object) {
					const auto [kept, fresh] = prints_.try_emplace(object, Print(*object).Value());
					Expect(fresh || kept->second == Print(*object).Value(), "changed: " + object->name.Str() + " where it is");
				});
			}

			void Save()
			{
				fs::create_directories(folder_);
				auto* session = editor.File();
				if (!session || session->Path().empty())
					saved_ = folder_ / ("map" + std::to_string(++maps_) + ".gmxmap");
				if (session)
				{
					std::string wrong;
					session->Save(saved_, [&](const std::expected<MapFile::Saved, std::string>& done) { wrong = done ? "" : done.error(); });
					session->Wait();
					Expect(wrong.empty(), "save: " + wrong);
					Expect(!editor.Changed(), "save: it's changed right after");
				}
				else
				{
					const auto done = MapFile(saved_).Save(editor.Map().Objects(), {});
					Expect(done.has_value(), "save: " + (done ? std::string() : done.error()));
				}
				const auto read = MapFile::Open(saved_, MapFile::For::Reading);
				Expect(read.has_value(), "save: can't be read, " + (read ? std::string() : read.error()));
				ExpectSame(read->objects, "save");
				Expect(read->warnings.empty(), "save: " + (read->warnings.empty() ? std::string() : read->warnings.front()));
			}

			void Reopen()
			{
				Save();
				const auto was = editor.Map().Objects();
				editor.Open(LoadedMap::New());
				auto read = LoadedMap::Read(saved_);
				Expect(read.has_value(), "reopen: " + (read ? std::string() : read.error()));
				editor.Open(std::move(*read));
				states_.clear();
				from_ = "undo";
				Expect(!editor.Changed(), "reopen: it's changed");
				ExpectSame(was, "reopen");
			}

			/// What's on disk while it's open has all that was done
			void Crash()
			{
				auto* session = editor.File();
				if (!session || session->Path().empty())
					return;
				session->Wait();
				Expect(!session->AutosaveFails(), "crash: autosave can't be written");
				const auto to = folder_ / ("crash" + std::to_string(++maps_) + ".gmxmap");
				fs::copy_file(saved_, to);
				const auto from = fs::path(saved_).replace_extension(), into = fs::path(to).replace_extension();
				for (const auto& entry : fs::recursive_directory_iterator(from))
				{
					const auto place = into / entry.path().lexically_relative(from);
					fs::create_directories(entry.is_directory() ? place : place.parent_path());
					if (!entry.is_directory() && entry.path().filename() != "lock")
						fs::copy_file(entry.path(), place);
				}
				const auto left = LoadedMap::Read(to);
				Expect(left.has_value(), "crash: " + (left ? std::string() : left.error()));
				ExpectSame(left->Map().Objects(), "crash");
			}

			void ExpectSame(const Table& other, const std::string& when)
			{
				const auto& now = editor.Map().Objects();
				Expect(now.Size() == other.Size(), when + ": another number of objects");
				now.ForEach([&](const ObjectPtr& object) {
					const auto& found = other.Find(object->id);
					const auto different = !found ? "all" : object == found ? "" : Difference(AsSaved(*object), AsSaved(*found));
					Expect(different.empty(), when + ": \"" + object->name.Str().substr(0, 40) + "\" has other " + different);
				});
			}

			// Checking

			/// An operation that was cancelled left all as it was
			void Ended(const Operation* before, const Left& left)
			{
				const auto* now = editor.Running();
				drag_ = drag_ && now;
				if (now && now != before)
					left_ = left;
				if (!before || now == before)
					return;
				if (editor.Last() != before && left_ && from_ != "undo" && !now)
				{
					const Left after(editor);
					Expect(after.state == left_->state && after.undo == left_->undo && after.redo == left_->redo, "cancel: it's an edit");
					Expect(after.selected == left_->selected && after.active == left_->active, "cancel: another selection");
					Expect(after.parts == left_->parts, "cancel: other parts are selected");
					Expect(after.mode == left_->mode && after.selectMode == left_->selectMode && after.tool == left_->tool, "cancel: another mode or tool");
					Expect(!editor.Carried(), "cancel: something's still carried");
				}
				if (!now)
					left_.reset();
			}

			void CheckState()
			{
				const auto [kept, fresh] = states_.try_emplace(editor.Map().State(), editor.Map().Objects());
				for (std::size_t bucket = 0; !fresh && bucket < Table::BucketCount; ++bucket)
					Expect(editor.Map().Objects().Same(kept->second, bucket), "undo: a state is another map than before");
			}

			void CheckObject(const Object& object, const std::string& when = {})
			{
				const auto name = when + "\"" + object.name.Str().substr(0, 40) + "\"";
				Expect(Finite(object.placement.origin) && Finite(object.placement.angles) && Finite(object.placement.scale), "number: where " + name + " is");
				const auto* mesh = std::get_if<MeshPtr>(&object.shape);
				if (!mesh)
					return;
				Expect(*mesh != nullptr, "mesh: " + name + " has none");
				if (checked_.contains(*mesh))
					return;
				CheckMesh(**mesh, name);
				checked_.emplace(*mesh, IsClosed(**mesh));
			}

			void CheckFields(const PropertyPanels& panels)
			{
				for (const auto& panel : panels)
				{
					for (const auto& row : panel.rows)
					{
						for (const auto& field : row.fields)
						{
							const auto name = "\"" + panel.name + "\" \"" + row.label + "\" " + field.name;
							if (field.kind != Property::Kind::Number)
							{
								Expect(field.kind == Property::Kind::Button || std::holds_alternative<bool>(field.value) == (field.kind == Property::Kind::Check), "field: " + name + " has another kind of value");
								continue;
							}
							Expect(std::holds_alternative<double>(field.value), "field: " + name + " has no number");
							const double value = field.Number();
							Expect(Finite(value), "number: field " + name);
							// what follows from the scale can be anything
							Expect(!field.set || row.label == "Dimensions" || (value >= field.min && value <= field.max), "limit: " + name + " is " + NumberWord(value));
						}
					}
				}
			}

			void Check(const Table& before)
			{
				CheckState();
				CheckObjects(before);
				CheckSelection();
				CheckIndexes();
				if (editor.Running())
				{
					editor.UpdateStage();
					if (editor.EditedMesh())
						CheckObject(*editor.Shown(editor.Editing()), "shown ");
				}
				CheckDrawn();

				for (const auto& tab : TabsFor(editor))
				{
					auto page = PageFor(editor, tab.tab);
					page.panels.push_back({"", std::move(page.top), true, nullptr, nullptr});
					CheckFields(page.panels);
				}
				for (int tab = 0; tab < 3; ++tab)
					CheckFields(SidebarPanels(editor, *editor.view, tab));
				if (const auto last = LastOperation(editor))
					CheckFields({*last});
				StatusOf(editor);
				ViewMenus(editor.mode);
				CheckTools();
			}

			void CheckObjects(const Table& before)
			{
				const auto& objects = editor.Map().Objects();
				std::size_t count = 0, folders = 0;
				for (std::size_t bucket = 0; bucket < Table::BucketCount; ++bucket)
				{
					Id last;
					for (const auto& object : objects.At(bucket))
					{
						Expect(object && object->id && Table::BucketOf(object->id) == bucket && last < object->id, "id: missing, twice or in another's place");
						last = object->id;
						++count;
						folders += IsFolder(*object);
						if (before.Find(object->id) != object)
							CheckObject(*object);
						Id at = object->folder;
						for (int depth = 0; at; ++depth)
						{
							const auto& folder = objects.Find(at);
							Expect(folder && IsFolder(*folder), "folder: the one \"" + object->name.Str() + "\" is in isn't there");
							Expect(depth < 64, "folder: \"" + object->name.Str() + "\" is in itself");
							at = folder->folder;
						}
					}
				}
				Expect(count == objects.Size() && editor.ObjectCount() == count - folders, "count: of objects");
				// it cuts pieces off some of the faces there
				if (editor.mode == Mode::Edit && (from_ == "tool.clip" || from_ == "tool.confirm"))
					return;
				// edges and vertices extrude to faces with nothing behind them
				if (std::ranges::any_of(Opens, [&](std::string_view word) { return from_.contains(word); }) || (from_.contains("extrude") && kind_ != static_cast<int>(PartKind::Faces)))
					return;
				before.ForEach([&](const ObjectPtr& object) {
					const auto& now = objects.Find(object->id);
					if (!now || now == object)
						return;
					const auto *from = std::get_if<MeshPtr>(&object->shape), *to = std::get_if<MeshPtr>(&now->shape);
					if (!from || !to || *from == *to)
						return;
					const auto was = checked_.find(*from);
					Expect(was == checked_.end() || !was->second || checked_.at(*to), "hole: in \"" + object->name.Str() + "\" after " + from_);
				});
			}

			/// What strokes left is what its layers give, once it's known to be
			void CheckGround(const Object& object)
			{
				const auto& heightmap = std::get<HeightmapPtr>(object.shape);
				Expect(HasPoints(heightmap), "ground: no points");
				std::set<std::pair<int, std::uint32_t>> places;
				for (const auto& tile : heightmap->result)
					Expect(tile && tile->Size() && places.emplace(tile->channel, tile->y * 65536 + tile->x).second, "ground: a tile twice");
				if (editor.Running() || !KnownWhole(heightmap) || heightmap == ground_)
					return;
				ground_ = heightmap;
				auto whole = object;
				auto empty = *heightmap;
				empty.result.clear();
				whole.shape = std::make_shared<const Heightmap>(std::move(empty));
				PutTogether(whole);
				const auto& again = std::get<HeightmapPtr>(whole.shape)->result;
				Expect(again.size() == heightmap->result.size(), "ground: other tiles than its layers give");
				for (const auto& tile : heightmap->result)
					Expect(std::ranges::any_of(again, [&](const HeightTilePtr& other) { return *other == *tile; }), "ground: a tile isn't what its layers give");
			}

			void CheckSelection()
			{
				const auto& objects = editor.Map().Objects();
				for (const auto id : editor.selection.Ids())
					Expect(editor.Shown(id) != nullptr, "selection: something that isn't there");
				std::size_t selected = 0;
				objects.ForEach([&](const ObjectPtr& object) { selected += !IsFolder(*object) && editor.IsSelected(*object); });
				Expect(editor.selection.Empty() ? !editor.selection.Active() : editor.selection.Has(editor.selection.Active()), "selection: the active one isn't selected");
				Expect(editor.Running() || editor.SelectedObjects() == selected, "count: of selected objects");
				Expect((editor.mode == Mode::Object) == !editor.Editing(), "mode: Object Mode with a mesh or another without");
				if (editor.mode == Mode::Object)
					return Expect(!editor.Parts(), "selection: parts in Object Mode");
				Expect(editor.Shown(editor.Editing()) && editor.selection.Active() == editor.Editing(), "mode: another object is active");
				if (const auto ground = SculptedGround(editor))
				{
					Expect(!editor.Parts(), "selection: parts of a heightmap");
					CheckGround(*ground);
					return;
				}
				const auto mesh = editor.EditedMesh();
				Expect(mesh != nullptr, "mode: what's edited has no mesh");
				const auto parts = editor.Parts();
				Expect((editor.mode == Mode::Edit) == (parts != nullptr), "selection: no parts in Edit Mode");
				if (!parts)
					return;
				Expect(parts->Fits(*mesh), "selection: parts of another mesh");
				Expect(parts->active == MeshParts::None || parts->active < parts->Own().size(), "selection: the active part isn't there");
				Expect(editor.Running() || static_cast<int>(parts->kind) == editor.selectMode, "selection: another kind than the select mode");
				auto followed = *parts;
				followed.Follow(*mesh);
				Expect(followed.vertices == parts->vertices && followed.edges == parts->edges && followed.faces == parts->faces, "selection: vertices, edges and faces don't go together");
			}

			/// What follows the edits is as it would be from the start
			void CheckIndexes()
			{
				const auto& objects = editor.Map().Objects();
				SpatialIndex places({}, Threads::One);
				places.Build(objects);
				ObjectTree tree(objects);
				objects.ForEach([&](const ObjectPtr& object) {
					const auto a = places.BoundsOf(object->id), b = editor.Places().BoundsOf(object->id);
					Expect(a.Empty() == b.Empty() && (a.Empty() || (a.low == b.low && a.high == b.high)), "places: the box of \"" + object->name.Str() + "\"");
					Expect(a.Empty() || (Finite(a.low) && Finite(a.high)), "number: the box of \"" + object->name.Str() + "\"");
					if (IsFolder(*object))
						tree.SetOpen(object->id, editor.Tree().IsOpen(object->id));
				});
				Expect(places.Size() == editor.Places().Size(), "places: another number of them");
				Expect(tree.FolderCount() == editor.Tree().FolderCount(), "tree: another number of folders");
				const auto rows = [](const ObjectTree& of) {
					std::vector<std::pair<Id, std::size_t>> found;
					of.Visit(0, of.RowCount(), [&](std::size_t, const ObjectTree::Row& row) { found.emplace_back(row.object->id, row.inside); });
					return found;
				};
				const auto shown = rows(editor.Tree());
				Expect(editor.Tree().Searching() || shown == rows(tree), "tree: other rows");
			}

			/// What was sent is what sending all of it again gives
			void CheckDrawn()
			{
				const bool wires = views_[0].shading == Shading::Wireframe || views_[1].shading == Shading::Wireframe;
				live_.Update(wires);
				wires_ = wires_ || wires;
				SummingTarget target;
				std::map<std::string, Sum> a = target_.Sums(), b;
				{
					LiveMeshes again(editor, target);
					again.SetColors(Colors);
					again.Update(wires_);
					b = target.Sums();
				}
				for (const auto* one : {&target_, &target})
					Expect(one->Wrong().empty(), one->Wrong());
				Expect(target.Empty(), "drawn: something's left when it's gone");
				for (const auto* sums : {&a, &b})
				{
					for (const auto& [name, sum] : *sums)
					{
						const auto& other = sums == &a ? b : a;
						const auto found = other.find(name);
						Expect(found != other.end() && found->second == sum, "drawn: " + name + " is different from all sent again");
					}
				}
			}

			void CheckTools()
			{
				ViewShapes shapes;
				for (const auto& view : views_)
				{
					if (const auto* running = editor.Running())
					{
						running->Draw(editor, view, Colors, shapes);
						running->Status(editor);
						continue;
					}
					for (const auto& handles : editor.handles)
						handles->Draw(editor, view, Colors, shapes);
				}
				for (const auto* lines : {&shapes.lines, &shapes.over})
				{
					for (const auto& line : *lines)
						Expect(Finite(line.from) && Finite(line.to), "number: a line that's drawn");
				}
				for (const auto& triangle : shapes.triangles)
					Expect(Finite(triangle.corners[0]) && Finite(triangle.corners[1]) && Finite(triangle.corners[2]), "number: a triangle that's drawn");
				for (const auto& line : shapes.flat)
				{
					for (const auto& point : line.points)
						Expect(Finite(point.x) && Finite(point.y), "number: a line over the view");
				}
			}

			static inline int worlds_ = 0;
			fs::path folder_;
			fs::path saved_;
			int maps_ = 0;
			ViewState views_[2];
			SummingTarget target_;
			LiveMeshes live_{editor, target_};
			bool wires_ = false;
			/// The command or tool all that's done came from
			std::string from_;
			/// What was picked then
			int kind_ = 0;
			bool drag_ = false;
			Id added_;
			/// Before the one that runs
			std::optional<Left> left_;
			std::unordered_map<std::uint64_t, Table> states_;
			std::unordered_map<ObjectPtr, std::uint64_t> prints_;
			/// Whether each mesh that was looked at is closed
			std::unordered_map<MeshPtr, bool> checked_;
			/// The last one checked
			HeightmapPtr ground_;
		};

		/// All of them, or with dice as many more as count
		std::optional<steps::Failure> Play(steps::Guard& guard, Steps& list, Dice* dice = nullptr, std::size_t count = 0)
		{
			steps::Failure failure;
			steps::detail::going = &list;
			failure.wrong = guard.Run([&] {
				World world;
				for (std::size_t i = 0; i < std::max(list.size(), count); ++i)
				{
					if (i == list.size())
						list.push_back(world.Next(*dice));
					failure.at = i;
					world.Do(list[i]);
				}
				world.End();
			});
			steps::detail::going = nullptr;
			return failure.wrong.empty() ? std::nullopt : std::optional(failure);
		}

		void Fail(steps::Guard& guard, const std::string& title, const Steps& list, steps::Failure failure)
		{
			const auto shorter = steps::Shrink(list, failure, [&](const Steps& some) {
				auto copy = some;
				return Play(guard, copy);
			}, steps::NumberFrom("GMX_EDITOR_FUZZ_SHRINK", 20.0));
			std::string text;
			for (const auto& step : shorter)
				text += step + "\n";
			ADD_FAILURE() << title << ", " << failure.wrong << "\n" << shorter.size() << " of " << list.size() << " steps:\n" << text;
		}
	}

	TEST(EditorFuzz, RandomUse)
	{
		steps::Guard guard;
		const auto start = std::chrono::steady_clock::now();
		const auto took = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
		// the same seeds everywhere unless it's asked to go on, fewer on a slow machine
		const bool on = !steps::TextFrom("GMX_EDITOR_FUZZ_SECONDS").empty();
		const double seconds = steps::NumberFrom("GMX_EDITOR_FUZZ_SECONDS", 10.0);
		const auto first = static_cast<std::uint64_t>(steps::NumberFrom("GMX_EDITOR_FUZZ_SEED", 1.0));
		const auto most = static_cast<std::size_t>(steps::NumberFrom("GMX_EDITOR_FUZZ_FAILURES", 3.0));
		constexpr const char* maps[] = {"map ugly", "map ugly", "map ugly", "map small", "map small", "map street"};
		std::set<std::string> wrongs;
		std::map<std::string, std::size_t> ran;
		std::size_t count = 0;
		auto seed = first;
		for (; (seed == first || took() < seconds) && (on || seed < first + 20) && wrongs.size() < most; ++seed)
		{
			const auto title = "seed " + std::to_string(seed);
			steps::detail::title = title.c_str();
			Dice dice(seed);
			Steps list{dice.Of(maps)};
			const auto failure = Play(guard, list, &dice, 60);
			steps::detail::title = "";
			count += list.size();
			for (const auto& step : list)
			{
				if (const Words words(step); words.At(0) == "run")
					++ran[words.At(1)];
			}
			// the same thing only once
			if (failure && !steps::Ignored(failure->wrong) && wrongs.insert(steps::Bare(failure->wrong)).second)
				Fail(guard, title, list, *failure);
		}
		std::printf("%zu steps of seeds %llu to %llu, %zu different commands, the slowest %lld ms: %s\n", count, static_cast<unsigned long long>(first), static_cast<unsigned long long>(seed - 1), ran.size(),
			static_cast<long long>(World::slowest.first), World::slowest.second.c_str());
	}

	TEST(EditorFuzz, StepsFromAFile)
	{
		const auto path = steps::TextFrom("GMX_EDITOR_FUZZ_STEPS");
		if (path.empty())
			GTEST_SKIP();
		std::ifstream file(path);
		ASSERT_TRUE(file) << path;
		Steps list;
		for (std::string line; std::getline(file, line);)
		{
			while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
				line.pop_back();
			if (!line.empty() && line[0] != '#')
				list.push_back(line);
		}
		steps::Guard guard;
		if (const auto failure = Play(guard, list))
			Fail(guard, path, list, *failure);
	}

	/// Each one that can run, on every mesh when it's for them, cancelled and then done
	TEST(EditorFuzz, EveryCommand)
	{
		steps::Guard guard;
		steps::detail::title = "every command";
		std::vector<std::string> names;
		{
			const Editor editor;
			for (const auto& command : editor.commands.All())
			{
				if (command.run)
					names.push_back(command.id);
			}
		}
		const auto meshes = UglyMeshes().size();
		const std::string uses[] = {"move 10 10", "", "move 60 -30", "wheel 60 -30 1", "key 1", "key Backspace", "move -80 20 shift"};
		std::set<std::string> wrongs;
		std::vector<std::pair<std::int64_t, std::string>> longest;
		for (std::size_t each = 0; each < names.size() && wrongs.size() < 10; ++each)
		{
			const auto& name = names[each];
			const auto place = Editor().commands.Find(name)->place;
			const bool parts = place == "Mesh" || name == "object.move";
			// a third of them each unless it's asked to go on. Those that don't look inside one have one
			const auto apart = !parts ? meshes : steps::TextFrom("GMX_EDITOR_FUZZ_SECONDS").empty() ? 3 : 1;
			for (std::size_t which = each % apart; which < meshes; which += apart)
			{
				Steps list{"map mesh " + std::to_string(which)};
				if (parts)
				{
					list.push_back("run mode.edit");
					list.push_back("parts " + std::to_string(which) + " 0.4 " + std::to_string((which + each) % 3));
				}
				else
					list.push_back("rows 0 1");
				for (const char* end : {"key Esc", "key Enter"})
				{
					for (const auto& use : uses)
						list.push_back(use.empty() ? "run " + name : use);
					list.push_back(end);
				}
				for (const char* step : {"again", "undo 3", "redo 3", "save"})
					list.push_back(step);
				const auto began = steps::detail::Now();
				const auto failure = Play(guard, list);
				longest.emplace_back(steps::detail::Now() - began, name);
				if (failure && !steps::Ignored(failure->wrong) && wrongs.insert(name + std::string(steps::KindOf(failure->wrong))).second)
					Fail(guard, name, list, *failure);
			}
		}
		std::ranges::sort(longest, std::greater());
		std::printf("%zu commands, %zu runs, the longest", names.size(), longest.size());
		for (std::size_t i = 0; i < std::min<std::size_t>(longest.size(), 5); ++i)
			std::printf(" %lld ms %s", static_cast<long long>(longest[i].first), longest[i].second.c_str());
		std::printf("\n");
	}

	TEST(EditorFuzz, LooseEdgesAreSaved)
	{
		const auto folder = fs::temp_directory_path() / ("gmx_editor_edges_" + Id::New().Text());
		fs::create_directories(folder);
		const auto map = UglyMap();
		EXPECT_TRUE(MapFile(folder / "map.gmxmap").Save(map, {}));
		if (const auto read = MapFile::Open(folder / "map.gmxmap"); read)
		{
			map.ForEach([&](const ObjectPtr& object) {
				const auto* mesh = std::get_if<MeshPtr>(&object->shape);
				if (!mesh)
					return;
				EXPECT_EQ((*mesh)->EdgeCount(), std::get<MeshPtr>(read->objects.Find(object->id)->shape)->EdgeCount()) << object->name.Str();
			});
		}
		else
			ADD_FAILURE() << read.error();
		std::error_code ignored;
		fs::remove_all(folder, ignored);
	}

	/// What's planted is found with few steps
	TEST(EditorFuzz, StepsGetFewer)
	{
		steps::Guard guard;
		Dice dice(3);
		Steps list{"map small"};
		for (int i = 0; i < 40; ++i)
			list.push_back("select " + std::to_string(dice.Below(1000)));
		list.insert(list.begin() + 10, "one 512.25");
		list.insert(list.begin() + 30, "two");
		steps::Failure failure{30, "planted: x"};
		const auto play = [&](const Steps& some) -> std::optional<steps::Failure> {
			bool one = false;
			for (std::size_t i = 0; i < some.size(); ++i)
			{
				one = one || some[i].starts_with("one");
				if (one && some[i] == "two")
					return steps::Failure{i, guard.Run([] { throw Wrong("planted: y"); })};
			}
			return std::nullopt;
		};
		EXPECT_EQ(steps::Shrink(list, failure, play, 5.0), (Steps{"map small", "one 0", "two"}));
		EXPECT_EQ(failure.wrong, "planted: y");
		EXPECT_EQ(guard.Run([] {}), "");
		// a crash doesn't end the program
		EXPECT_TRUE(guard.Run([] {
			volatile int* volatile nowhere = nullptr;
			*nowhere = 1;
		}).starts_with("crash"));
	}
}
