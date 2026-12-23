#pragma once

#include "editor/sculpt.h"
#include "editor_qt/logic/operation.h"
#include "editor_qt/logic/sculpt_settings.h"
#include "editor_qt/logic/typed_numbers.h"

#include "gmx/math/vector.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gmx::editor
{
	/// The object in Sculpt Mode as brushes see it, and its place
	struct Sculpted
	{
		std::shared_ptr<SculptMesh> mesh;
		Placement placement;

		// between the mesh's space and the world
		math::Vector3d Out(const math::Vector3d& place) const;
		math::Vector3d In(const math::Vector3d& way) const;
		Ray In(const Ray& ray) const;
		/// Of one in the mesh's space, to the world's
		math::Vector3d OutNormal(const math::Vector3d& normal) const;
		/// Of one that has the object's scale already
		math::Vector3d Turned(const math::Vector3d& normal) const;
		/// Of a view's circle at a place, in the world
		double RadiusAt(const SculptSettings& settings, const ViewState& view, const math::Vector3d& place) const;
	};

	/// The brush's circle on the mesh, and strokes from it
	class BrushCircle : public Handles
	{
	public:
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Hover(const Editor& editor, const Pointer& at) override;
		OperationPtr Grab(const Editor& editor, const Pointer& at) override;
		void Leave() override { over_ = nullptr; }
		bool Always(const Editor& editor) const override;

	private:
		/// None outside Sculpt Mode
		std::optional<Sculpted> Open(const Editor& editor) const;

		/// Kept from stroke to stroke
		mutable std::shared_ptr<SculptMesh> mesh_;
		const ViewState* over_ = nullptr;
	};

	/// A brush drawn over the mesh, one step of undo
	class StrokeOperation : public Operation
	{
	public:
		StrokeOperation(Sculpted sculpted, const SculptSettings& settings, const Pointer& at);

		std::string Name() const override;
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;
		bool Wraps() const override { return false; }

	private:
		struct Sample
		{
			double x = 0.0, y = 0.0;
			double pressure = 1.0;
		};

		void Follow(const Sample& to);
		void Touch(const Sample& at);
		/// On the plane through where it started that faces the view
		math::Vector3d OnPlane(const Sample& at) const;

		Sculpted sculpted_;
		SculptSettings settings_;
		Brush brush_;
		bool invert_ = false;
		const ViewState* view_ = nullptr;
		/// As it was when it started
		Camera camera_;
		int height_ = 1;
		std::vector<Sample> waiting_;
		Sample last_;
		bool started_ = false;
		Dab dab_;
		/// The circle's, in the view
		double pixels_ = 0.0;
		math::Vector3d start_, startNormal_, lastPlane_;
		Pointer pointer_;
	};

	/// The radius or strength from how far the mouse is from the circle's middle
	class BrushSizeOperation : public Operation
	{
	public:
		BrushSizeOperation(SculptSettings& settings, bool strength);
		~BrushSizeOperation() override;

		std::string Name() const override { return strength_ ? "Strength" : "Radius"; }
		void Do(Stage&, bool last) override { done_ = done_ || last; }
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor& editor) const override;
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override;

	private:
		double Value() const { return strength_ ? settings_.Now().strength : settings_.Radius(); }
		void Set(double value);
		double PixelsOf(double value) const;

		SculptSettings& settings_;
		bool strength_;
		double was_;
		bool done_ = false;
		const ViewState* view_ = nullptr;
		double x_ = 0.0, y_ = 0.0;
		/// Slower with Shift, so not always where the mouse is
		double distance_ = 0.0;
		Pointer last_;
		double unitsPerPixel_ = 1.0;
		TypedNumbers typed_{1};
	};

	/// As the header and the Tool tab have them
	Property SculptRadius(Editor& editor);
	Property SculptStrength(Editor& editor);

	/// Sculpt Mode's commands, circle and Tool tab
	void AddSculpting(Editor& editor);
}
