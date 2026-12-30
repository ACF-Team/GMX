#include "recipe/builtin.h"

#include "recipe/embedded.h"

namespace gmx::recipe
{
	namespace
	{
		using gmxlists::Column;
		using gmxlists::Kind;

		Column Whole(const char* name) { return {name}; }
		Column Real(const char* name) { return {name, Kind::Float}; }
		Column Material(const char* name) { return {name, Kind::Material}; }
		Column Sixteenths(const char* name) { return {name, Kind::Number, 1.0f / 16.0f}; }
		Column RowOf(const char* name, std::uint32_t list) { return {name, Kind::Row, 1.0f, list}; }
		Column SharedRow(const char* name, std::uint32_t list) { return {name, Kind::SharedRow, 1.0f, list}; }
	}

	gmxrecipes::Recipe BuildingRecipe()
	{
		gmxrecipes::Recipe recipe;
		recipe.name = "building";
		recipe.farLevels = 2;
		recipe.text.assign(embedded::building, embedded::buildingSize);
		recipe.shared = {
			{"styles", {Material("wall"), Material("shop"), Material("roofflat"), Material("roofpitched"), Material("flat"), Real("storeyheight"), Real("baywidth"),
						   Real("parapet"), Real("parapetwidth"), Real("overhang"), Real("pitch"), Real("roofrise"), Real("roofscale"), Real("wallu"), Real("wallv"), Real("shopu"), Real("shopv"), Whole("walltiles"),
						   Whole("shoptiles"), RowOf("tintfirst", BuildingTints), Whole("tintcount"), Whole("wallcolour"), Whole("flatcolour"), Whole("pitchedcolour")}},
			{"tints", {Whole("colour")}},
		};
		recipe.lists = {
			{"corners", {Whole("x"), Whole("y")}},
			{"buildings", {Whole("count"), SharedRow("style", BuildingStyles), Sixteenths("ground"), Sixteenths("floor"), Sixteenths("eave"), Whole("roof"), Whole("seed")}},
			{"boxes", {Whole("x"), Whole("y"), Whole("bottom"), Whole("height"), Whole("halflong"), Whole("halfshort"), Whole("turn"), Whole("rise"), Whole("wall"), Whole("roof")}},
		};
		recipe.sharedRows.resize(recipe.shared.size());
		return recipe;
	}

	gmxrecipes::Recipe SurfaceRecipe()
	{
		gmxrecipes::Recipe recipe;
		recipe.name = "surface";
		recipe.farLevels = 2;
		recipe.text.assign(embedded::surface, embedded::surfaceSize);
		recipe.shared = {{"materials", {Material("material")}}};
		recipe.lists = {
			{"points", {Sixteenths("x"), Sixteenths("y"), Sixteenths("z")}},
			{"mappings", {Real("ux"), Real("uy"), Real("vx"), Real("vy")}},
			{"pieces", {Whole("kind"), Whole("solid"), Whole("fresh"), SharedRow("material", 0), RowOf("mapping", SurfaceMappings), {"u", Kind::Number, 0.25f}, {"v", Kind::Number, 0.25f},
						   Whole("count")}},
			{"fans", {Whole("count")}},
			{"corners", {RowOf("point", SurfacePoints)}},
			{"walls", {RowOf("a", SurfacePoints), RowOf("b", SurfacePoints), Sixteenths("down"), Sixteenths("more"), Whole("turned")}},
			{"loose", {RowOf("point", SurfacePoints), Whole("u"), Whole("v")}},
		};
		recipe.sharedRows.resize(recipe.shared.size());
		return recipe;
	}

	gmxrecipes::Recipe PanelRecipe()
	{
		const auto place = [](const char* name) { return Column{name, Kind::Number, 1.0f / 64.0f}; };
		const auto way = [](const char* name) { return Column{name, Kind::Number, 1.0f / 32768.0f}; };
		const auto step = [](const char* name) { return Column{name, Kind::Number, 1.0f / 32.0f}; };
		gmxrecipes::Recipe recipe;
		recipe.name = "panel";
		recipe.text.assign(embedded::panel, embedded::panelSize);
		recipe.shared = {{"materials", {Material("material")}}};
		recipe.lists = {
			{"planes", {place("x"), place("y"), place("z"), way("rx"), way("ry"), way("rz"), way("ux"), way("uy"), way("uz"), SharedRow("material", 0), Whole("count")}},
			{"quads", {step("left"), step("right"), step("top"), step("bottom"), Sixteenths("u0"), Sixteenths("v0"), Sixteenths("u1"), Sixteenths("v1")}},
		};
		recipe.sharedRows.resize(recipe.shared.size());
		return recipe;
	}

	gmxrecipes::Recipe LiquidRecipe()
	{
		const auto fine = [](const char* name) { return Column{name, Kind::Number, 1.0f / 64.0f}; };
		const auto quarters = [](const char* name) { return Column{name, Kind::Number, 0.25f}; };
		gmxrecipes::Recipe recipe;
		recipe.name = "liquid";
		recipe.steps = 2;
		recipe.text.assign(embedded::liquid, embedded::liquidSize);
		recipe.shared = {
			{"bodies", {Material("material"), Material("under"), Whole("contents"), Whole("sea"), fine("height"), quarters("depth"), quarters("low"), quarters("high"), quarters("flow"), Whole("blend"),
						   Whole("model")}},
			{"rings", {RowOf("body", LiquidBodies), Whole("count")}},
			{"corners", {Sixteenths("x"), Sixteenths("y")}},
			{"rivers", {RowOf("body", LiquidBodies), Sixteenths("length"), Whole("into"), Whole("outof"), fine("intoheight"), fine("outofheight")}},
		};
		recipe.lists = {
			{"stretches", {SharedRow("river", LiquidRivers), Sixteenths("along"), Whole("count")}},
			{"rows", {Sixteenths("x"), Sixteenths("y"), Sixteenths("z"), Whole("turn"), quarters("width"), quarters("depth"), fine("speed")}},
		};
		recipe.sharedRows.resize(recipe.shared.size());
		return recipe;
	}
}
