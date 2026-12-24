#pragma once

#include "editor_qt/logic/operation.h"

#include <map>
#include <string>
#include <utility>

namespace gmx::editor
{
	/// Puts a material on the faces the mouse goes over, or on whole meshes
	class PaintOperation : public Operation
	{
	public:
		PaintOperation(std::string material, bool whole) : material_(std::move(material)), whole_(whole) {}

		std::string Name() const override { return "Apply Texture"; }
		void Do(Stage& stage, bool last) override;
		bool Begin(const Editor& editor, const Pointer& at, bool drag) override;
		Step On(const Editor& editor, const OperationInput& input) override;
		std::string Status(const Editor&) const override { return material_; }

	private:
		void Paint(const Editor& editor, const Pointer& at);

		std::string material_;
		bool whole_ = false;
		Pointer last_;
		std::map<Id, MeshPtr> painted_;
		std::map<Id, bool> done_;
	};

	/// The material of the face under the mouse becomes the browser's. False when there's none
	bool PickMaterial(Editor& editor, const Pointer& at);
	/// Something from the browser let go of over a view: a material on the face there, or with Shift the whole mesh, and a
	/// model's prop or an entity on the surface
	void Drop(Editor& editor, std::size_t library, const std::string& item, const Pointer& at);
	/// On the selected faces of the mesh in Edit Mode
	void AssignMaterial(Editor& editor);
	/// The faces with the picked slot's material
	void SelectMaterial(Editor& editor, bool selected);
}
