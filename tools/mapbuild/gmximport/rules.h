//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Road and sign import rules: tables matched against OpenStreetMap's tags, first match wins for a road, giving roads
// their profile, width, sidewalks and material, and placing gmx_sign entities
//
//=============================================================================//

#ifndef RULES_H
#define RULES_H
#pragma once

#include "georef.h"
#include "osm.h"
#include "dvector.h"
#include "hammer/hammermesh.h"

#include <string>
#include <vector>

using Tags = osm::Tags;

namespace roadrules
{
	enum
	{
		OpIs,
		OpIsNot,
		OpAtLeast,
		OpAtMost,
		OpHas,
		OpCount
	};
	extern const char *const g_OpNames[OpCount];

	enum
	{
		WidthFromTag,
		WidthFixed,
		WidthCount
	};
	extern const char *const g_WidthNames[WidthCount];

	enum
	{
		TurnLanesFromTag,
		TurnLanesWholeBlock,
		TurnLanesCount
	};
	extern const char *const g_TurnLaneNames[TurnLanesCount];

	enum
	{
		SidewalksFromTagOrBoth,
		SidewalksFromTagOrNone,
		SidewalksBoth,
		SidewalksNone,
		SidewalksCount
	};
	extern const char *const g_SidewalkNames[SidewalksCount];

	struct Condition
	{
		std::string tag;
		int nOp = OpIs;
		// OpIs and OpIsNot take several, with commas between
		std::string value;
	};

	// How big a road's parts are, in metres
	struct Sizes
	{
		double flLane = 3.7;
		// what a road with its lanes tagged has beside them: shoulders, gutters, parking
		double flBesideLanes = 2.5;
		// beside a marked road's lanes: the strip its edge line is on
		double flEdge = 1.0;
		double flSidewalk = 2.0;
		// a sidewalk's top over the road
		double flKerb = 0.15;
		// the profile's sides go this far straight down, past ground that's lower beside the road
		double flSkirt = 2.4;
		// a bridge's thickness, deck to underside
		double flSlab = 1.2;
		double flWall = 0.35, flWallHeight = 0.85;
		// a pillar's side, and how high the beam on top of them is
		double flPillar = 1.3, flPillarCap = 0.98;
		std::string sidewalkMaterial = "concrete/concretefloor019a", bridgeMaterial = "concrete/concretewall004a";
		// recipes' settings its curves get, "junctions.corner", as the file has them: in units, or metres with an m after
		std::vector<std::pair<std::string, std::string>> recipeValues;
	};

	struct Rule
	{
		std::string name;
		Sizes sizes;
		// all of them hold. None matches every tagged object
		std::vector<Condition> conditions;
		// a visgroup the object is in, "" for anywhere
		std::string area;
		// a profile curve's name (its profile tag), "" for the generated one
		std::string profile;
		int nWidth = WidthFromTag;
		// metres. With WidthFromTag, for an object without a width tag
		double flWidth = 5.0;
		int nSidewalks = SidewalksFromTagOrNone;
		// "" for the map's road material
		std::string material;
		// hammermesh::CurveLighting
		int nLighting = 0;
		// lane lines on the generated profile's deck, in the map's lane textures
		bool bMarkings = false;
		// a lane for turning at a junction goes on to the next, or is as long as its way
		int nTurnLanes = TurnLanesFromTag;
		// what the lane textures' names start with, "" for the map's
		std::string lanes;
		// the material's size, 0 for the usual
		double flTextureScale = 0.0;
		// round its bends rather than straight from point to point
		bool bSmooth = false;
		// walls along a bridge's sides
		bool bBridgeWalls = false;
		// metres between a bridge's pillars, 0 for none
		double flPillars = 0.0;
	};
	typedef std::vector<Rule> Rules;

	// Which sides of a road have a sidewalk, looking along it
	enum Sides
	{
		SidesNone,
		SidesBoth,
		SidesLeft,
		SidesRight,
	};

	inline const Sizes &Usual()
	{
		static const Sizes s_Usual;
		return s_Usual;
	}

	// What a rule gives an object
	struct Road
	{
		// -1 when no rule matches
		int nRule = -1;
		// its rule's
		const Sizes *pSizes = &Usual();
		std::string profile;
		double flWidth = 5.0;
		int nSides = SidesNone;
		std::string material;
		int nLighting = 0;
		// a bridge tag: its generated profile has a slab under the deck
		bool bBridge = false;
		// marked lanes going the curve's way and against it. None without lane markings
		int nLanesForward = 0, nLanesBackward = 0;
		// a lane between those for turning left from either, with a yellow line on each side
		bool bTurnLane = false;
		std::string lanes;
		double flTextureScale = 0.0;
		bool bSmooth = false, bBridgeWalls = false;
		double flPillars = 0.0;
	};
	Road Evaluate( const Rules &rules, const Tags &tags );
	// How many marked lanes a road this wide has each way. Only for one with some already
	void NarrowTo( Road &road, const Tags &tags, double flWidthMetres );
	bool Matches( const std::vector<Condition> &conditions, const Tags &tags );
	bool IsOneWay( const Tags &tags );
	// A sidewalk's top over the road, in units
	double KerbHeight( const Road &road, const georef::Place &place );
	// A number at the start of a tag's value, as "12" or "12.5 m"; below zero without one
	double Number( const std::string &text );
	const std::string &TagOf( const Tags &tags, const char *pszKey );
	// One of the names, or its number
	int Choice( const char *pszValue, const char *const *pNames, int nCount );
	// A condition of a rules file, "tag|op|value". False when it isn't one
	bool ReadCondition( const char *pszValue, std::vector<Condition> &conditions );
	// A key of a rules file. Those before the first rule are sizes every rule starts with. False when there's nothing of
	// that name
	bool LoadKey( Rules &rules, Sizes &usual, const char *pszKey, const char *pszValue );
	// A value of Sizes::recipeValues in units
	double RecipeValue( const std::string &value, const georef::Place &place );

	// The map's lane textures as materials, each with the line at the strip's low side across and mirrored, and a
	// turning lane with its own on both. Empty names without lane markings
	struct LaneMaterials
	{
		std::string dash[2], yellow[2], edge[2], turn;
	};
	// What roads this wide with these sides and lanes share a profile by
	std::string ProfileKey( const Road &road );
	// The profile: the road's deck, a sidewalk block on the sides that have one and a side down the others
	hammermesh::CurveData ProfileShape( const Road &road, const georef::Place &place, const LaneMaterials &lanes );
	// Where the lanes going the curve's way start and those against it end, to the right of its middle, in units
	void LanesPart( const Road &road, const georef::Place &place, double &flForward, double &flBackward );
	// The middle of a profile's height: where the sweep puts a curve's points
	double MiddleOf( const hammermesh::CurveData &data );
}

namespace signrules
{
	enum
	{
		// at each matching node on a road, for the traffic coming to the nearest junction
		PlaceAtNode,
		// where a matching road starts, for the traffic coming onto it from one whose matched tags differ
		PlaceWhereValueChanges,
		// at each junction of a matching road, turned along the road
		PlaceAtJunction,
		// for each way traffic comes to the junction a matching node is at or just before, past the junction on its side
		PlaceAtApproach,
		// the same ways, short of the junction
		PlaceBeforeJunction,
		// a marking across the road at each matching node
		PlaceAcross,
		// a marking across each way traffic comes to the junction a matching node is at or just before
		PlaceAcrossApproach,
		PlaceCount
	};
	extern const char *const g_PlaceNames[PlaceCount];

	enum
	{
		SideRight,
		SideLeft,
		SideCount
	};
	extern const char *const g_SideNames[SideCount];

	struct Rule
	{
		std::string name;
		// all of them hold: on a road's tags for PlaceWhereValueChanges and PlaceAtJunction, else on a node's. A node's
		// have its road's too, as road:highway, and approach:width, the metres of its lanes the way they're for
		std::vector<roadrules::Condition> conditions;
		int nPlace = PlaceAtNode;
		int nSide = SideRight;
		// metres from the road's edge
		double flOffset = 1.0;

		// gmx_sign's keys. In text, {tag} is the tag's value and {tag:number} the number it starts with
		std::string model;
		int nSkin = 0;
		std::string text;
		std::string fontMaterial;
		double flTextHeight = 8.0;
		double textOrigin[3] = { 2.0, 0.0, 96.0 };
		bool bTwoSided = false;
		double flThickness = 0.25;
		std::string panelMaterial;
		double flPanelWidth = 0.0;
		double flPanelHeight = 16.0;
		// for PlaceAtApproach: the skin after nSkin for the traffic that crosses the junction's first road
		bool bSkinByWay = false;

		// a marking's paint, how far it goes along the road in metres, and its texture's scale along the road and across it
		std::string material;
		double flDepth = 0.0;
		double flScale[2] = { 0.25, 0.25 };
		// only over the lanes that come to the junction
		bool bLanesOnly = false;
	};

	// Those before the first rule are for all of them. False when there's nothing of that name
	bool LoadKey( std::vector<Rule> &rules, const char *pszKey, const char *pszValue );

	// A road as the signs see it
	struct Road
	{
		int64_t id;
		std::vector<DVector> points;
		const Tags *pTags;
		roadrules::Road rule;
		double flMiddle;
		// what of it junctions take, from one distance along it to another
		std::vector<std::pair<double, double>> cuts;
	};
	struct Node
	{
		int64_t id = 0;
		double x = 0, y = 0;
		Tags tags;
	};
	struct Sign
	{
		std::string rule;
		DVector origin;
		double flYaw;
		// it stands on one, the ground beside it otherwise
		bool bSidewalk = false;
		// gmx_sign's keys
		std::vector<std::pair<std::string, std::string>> values;
	};
	// Paint on a road: a curve straight across it with the rule's profile
	struct Marking
	{
		int nRule;
		DVector from, to;
		// degrees, as the road slopes along
		double flTilt;
	};
	struct Result
	{
		std::vector<Sign> signs;
		std::vector<Marking> markings;
	};
	Result Make( const std::vector<Rule> &rules, const std::vector<Road> &roads, const std::vector<Node> &nodes, const georef::Place &place );
}

#endif // RULES_H
