#pragma once

#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/sample.h"
#include "gmx/math/transform.h"

#include <gtest/gtest.h>

namespace gmx::editor
{
	using math::Vector3d;
	using Kind = OperationInput::Kind;
	using Button = OperationInput::Button;

	inline Object BoxAt(const Vector3d& at, const char* name)
	{
		Object object;
		object.id = Id::New();
		object.name = name;
		object.placement.origin = at;
		object.shape = BoxMesh({-32, -32, -32}, {32, 32, 32}, {"dev/dev_measuregeneric01"});
		return object;
	}

	/// Two boxes and a view from the front, a unit a pixel
	struct Bench
	{
		Editor editor;
		ViewState view;
		Id a, b;

		explicit Bench(const Vector3d& at = {})
		{
			auto one = BoxAt(at, "a"), two = BoxAt(at + Vector3d{4096, 0, 0}, "b");
			a = one.id;
			b = two.id;
			editor.Map().Do("Add", [&](Document::Draft& draft) {
				draft.Put(one);
				draft.Put(two);
			});
			view.width = view.height = 1000;
			view.camera.target = at;
			view.camera.LookFrom(Viewpoint::Front);
			view.camera.orthographic = true;
			view.camera.distance = view.camera.distance / view.camera.UnitsPerPixel(1000);
			editor.view = &view;
			editor.pointer = {&view, 0.0, 0.0};
			editor.Select(a, false);
		}

		const Object& Get(Id id) const { return *editor.Map().Objects().Find(id); }
		Vector3d At(Id id) const { return Get(id).placement.origin; }
		Vector3d ShownAt(Id id) const
		{
			const auto at = editor.Shown(id)->placement.origin;
			return editor.Carried() ? math::VectorTransform(at, *editor.Carried()) : at;
		}
		void Mouse(Kind kind, double x, double y, Button button = Button::None, bool ctrl = false, bool shift = false)
		{
			OperationInput input;
			input.kind = kind;
			input.at = {&view, x, y, ctrl, shift};
			input.button = button;
			editor.Input(input);
			editor.UpdateStage();
		}
		void Press(const char* key)
		{
			OperationInput input;
			input.kind = Kind::Key;
			input.at = editor.pointer;
			input.key = *Key::Parse(key);
			editor.Input(input);
			editor.UpdateStage();
		}
		/// A key each, Enter after them
		void Type(std::string_view command, std::initializer_list<const char*> keys)
		{
			ASSERT_TRUE(editor.commands.Run(command));
			for (const auto* key : keys)
				Press(key);
			Press("Enter");
		}
	};

	inline void ExpectNear(const Vector3d& a, const Vector3d& b, double near = 1.0e-6)
	{
		EXPECT_NEAR(a.x, b.x, near);
		EXPECT_NEAR(a.y, b.y, near);
		EXPECT_NEAR(a.z, b.z, near);
	}
}
