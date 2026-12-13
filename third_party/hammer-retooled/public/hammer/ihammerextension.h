//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: The interface between Hammer and the extension DLLs a game configuration loads.
//
// A game configuration lists extension DLLs ("Extensions" in its Hammer block). Hammer loads each one
// at startup and asks it for HAMMER_EXTENSION_INTERFACE_VERSION through its exported CreateInterface,
// the same export and signature as Source's interface factories:
//
//     extern "C" void *CreateInterface( const char *pszName, int *pReturnCode );
//
// Extension and Hammer are built separately, maybe with different compilers and runtimes, so only
// plain types and these interfaces cross: no STL, nothing allocated on one side and freed on the other.
// Strings passed in are only valid during the call, copy them to keep them.
// VMF keys and values are at most 1023 characters.
//
//=============================================================================//

#ifndef IHAMMEREXTENSION_H
#define IHAMMEREXTENSION_H
#pragma once

#include <stdint.h>
#include <stddef.h>

#define HAMMER_EXTENSION_INTERFACE_VERSION	"HammerExtension001"


// Map positions are double
struct HammerVector
{
	double x, y, z;
};

struct HammerVector2D
{
	double x, y;
};

struct HammerColor
{
	uint8_t r, g, b, a;
};

enum HammerViewType_t
{
	HAMMER_VIEW_3D,
	HAMMER_VIEW_2D,
	HAMMER_VIEW_LOGICAL,
};

// nFlags of the mouse callbacks (Win32 MK_ values)
enum
{
	HAMMER_MOUSE_LBUTTON	= 0x01,
	HAMMER_MOUSE_RBUTTON	= 0x02,
	HAMMER_MOUSE_SHIFT		= 0x04,
	HAMMER_MOUSE_CONTROL	= 0x08,
	HAMMER_MOUSE_MBUTTON	= 0x10,
};

enum HammerMessageLevel_t
{
	HAMMER_MSG_INFO,
	HAMMER_MSG_WARNING,
	HAMMER_MSG_ERROR,
};

class IHammerDocument;
class IHammerView;
class IHammerRender;
class IHammerTool;
class IHammerPanel;


//-----------------------------------------------------------------------------
// Map data
//-----------------------------------------------------------------------------

// An extension's own block in the VMF, read back as a tree
class IHammerChunkReader
{
public:
	virtual const char *GetName() = 0;

	virtual int GetKeyCount() = 0;
	virtual const char *GetKey( int nIndex ) = 0;
	virtual const char *GetValue( int nIndex ) = 0;
	// the first key with that name, pszDefault if there's none
	virtual const char *GetString( const char *pszKey, const char *pszDefault = "" ) = 0;

	virtual int GetChildCount() = 0;
	virtual IHammerChunkReader *GetChild( int nIndex ) = 0;
};

class IHammerChunkWriter
{
public:
	virtual void BeginChunk( const char *pszName ) = 0;
	virtual void KeyValue( const char *pszKey, const char *pszValue ) = 0;
	virtual void EndChunk() = 0;
};

// Saves and loads a top level block of the VMF, named GetChunkName()
class IHammerVMFHandler
{
public:
	virtual const char *GetChunkName() = 0;
	virtual void OnLoad( IHammerDocument *pDoc, IHammerChunkReader *pChunk ) = 0;
	// writes the block's keys and sub-chunks, Hammer writes the block itself. Not called when
	// HasData is false, so maps without the extension's data stay as they were.
	virtual void OnSave( IHammerDocument *pDoc, IHammerChunkWriter *pWriter ) = 0;
	virtual bool HasData( IHammerDocument *pDoc ) = 0;
};

// An extension's data in Hammer's undo history. Hammer asks for a snapshot when the data is kept
// (IHammerDocument::KeepUndoState) and when an undo or redo needs the current state.
class IHammerUndoable
{
public:
	virtual void *SaveUndoState( IHammerDocument *pDoc ) = 0;
	virtual void RestoreUndoState( IHammerDocument *pDoc, void *pState ) = 0;
	// Hammer is done with the snapshot
	virtual void FreeUndoState( void *pState ) = 0;
};


//-----------------------------------------------------------------------------
// Documents and views
//-----------------------------------------------------------------------------

class IHammerDocument
{
public:
	// full path of the VMF, empty for an unsaved map
	virtual const char *GetFileName() = 0;
	virtual bool IsActive() = 0;

	virtual void SetModified() = 0;
	virtual void Redraw() = 0;

	virtual float GetGridSpacing() = 0;
	virtual bool IsSnapEnabled() = 0;
	// to the grid when snapping is on, else to whole units
	virtual void Snap( HammerVector &vPoint ) = 0;

	// Undo: MarkUndoPosition starts an undo step, KeepUndoState then keeps the extension's data before
	// it changes. Map objects changed in the same step undo with it.
	virtual void MarkUndoPosition( const char *pszName ) = 0;
	virtual void KeepUndoState( IHammerUndoable *pUndoable ) = 0;
};

class IHammerView
{
public:
	virtual HammerViewType_t GetViewType() = 0;
	virtual IHammerDocument *GetDocument() = 0;

	virtual void GetViewportSize( int &nWidth, int &nHeight ) = 0;
	virtual void WorldToClient( HammerVector2D &vClient, const HammerVector &vWorld ) = 0;
	// 2D views: the point on the view's plane through the origin
	virtual void ClientToWorld( HammerVector &vWorld, const HammerVector2D &vClient ) = 0;
	virtual void BuildRay( const HammerVector2D &vClient, HammerVector &vStart, HammerVector &vEnd ) = 0;
	// The brush or displacement face under a point of a 3D view. False if there's none.
	virtual bool PickSurface( const HammerVector2D &vClient, HammerVector &vHit, HammerVector &vNormal ) = 0;

	virtual void GetCameraPosition( HammerVector &vPosition ) = 0;
	virtual void GetCameraAxes( HammerVector &vForward, HammerVector &vRight, HammerVector &vUp ) = 0;
	// 2D views: pixels per unit
	virtual float GetZoom() = 0;
	// 2D views: the world axes (0 x, 1 y, 2 z) along the view's width, height and depth
	virtual void GetAxes( int &nHorz, int &nVert, int &nThird ) = 0;

	virtual bool IsActive() = 0;
	virtual void Redraw() = 0;
};


//-----------------------------------------------------------------------------
// Drawing, from a tool's RenderTool2D / RenderTool3D
//-----------------------------------------------------------------------------

enum HammerHandleStyle_t
{
	HAMMER_HANDLE_SQUARE,
	HAMMER_HANDLE_CIRCLE,
	HAMMER_HANDLE_DIAMOND,
	HAMMER_HANDLE_CROSS,
};

enum HammerRenderMode_t
{
	HAMMER_RENDER_WIREFRAME,
	HAMMER_RENDER_FLAT,				// vertex/draw colour, no texture
	HAMMER_RENDER_FLAT_NOZ,			// the same, drawn over everything
	HAMMER_RENDER_TRANSLUCENT_FLAT,	// draw colour alpha
	HAMMER_RENDER_TEXTURED,
};

enum HammerPrimitive_t
{
	HAMMER_PRIMITIVE_TRIANGLES,
	HAMMER_PRIMITIVE_LINES,
};

struct HammerMeshVertex
{
	HammerVector position;
	HammerVector normal;
	float u, v;
	HammerColor color;
};

struct HammerMesh
{
	const HammerMeshVertex *pVertices;
	int nVertices;
	const uint32_t *pIndices;		// NULL draws the vertices in order
	int nIndices;
	HammerPrimitive_t primitive;
	const char *pszMaterial;		// a material path, NULL for the current render mode's flat colour
};

class IHammerRender
{
public:
	virtual IHammerView *GetHammerView() = 0;

	virtual void SetHammerRenderMode( HammerRenderMode_t eMode ) = 0;
	virtual void SetHammerDrawColor( const HammerColor &color ) = 0;
	virtual void SetHammerHandleStyle( int nSize, HammerHandleStyle_t eStyle ) = 0;
	virtual void SetHammerHandleColor( const HammerColor &color ) = 0;

	virtual void DrawHammerLine( const HammerVector &vStart, const HammerVector &vEnd ) = 0;
	virtual void DrawHammerBox( const HammerVector &vMins, const HammerVector &vMaxs, bool bFill ) = 0;
	virtual void DrawHammerSphere( const HammerVector &vCenter, float flRadius ) = 0;
	virtual void DrawHammerCircle( const HammerVector &vCenter, const HammerVector &vNormal, float flRadius, int nSegments ) = 0;
	virtual void DrawHammerPolyLine( int nPoints, const HammerVector *pPoints ) = 0;
	virtual void DrawHammerArrow( const HammerVector &vStart, const HammerVector &vEnd ) = 0;
	virtual void DrawHammerHandle( const HammerVector &vPoint ) = 0;
	// text at a world point, offset in pixels
	virtual void DrawHammerText( const HammerVector &vPoint, int nOffsetX, int nOffsetY, const char *pszText ) = 0;
	virtual void DrawHammerMesh( const HammerMesh &mesh ) = 0;
	// a studio model, as entities draw theirs. vAngles: pitch, yaw, roll
	virtual void DrawHammerModel( const char *pszModel, const HammerVector &vOrigin, const HammerVector &vAngles ) = 0;
};


//-----------------------------------------------------------------------------
// Tools
//-----------------------------------------------------------------------------

struct HammerToolInfo
{
	const char *pszName;
	const char *pszTooltip;			// also the status bar text
	const uint8_t *pIconRGBA;		// the tool palette button, nIconWidth x nIconHeight RGBA8888
	int nIconWidth;
	int nIconHeight;
	const char *pszKeybind;			// the name in the keybind editor, NULL for none
};

// The same callbacks as Hammer's own tools (CBaseTool). The bool callbacks return true when they
// handled the event. One tool serves every open map: the view says which.
class IHammerTool
{
public:
	virtual ~IHammerTool() {}

	virtual void OnActivate( IHammerDocument * /*pDoc*/ ) {}
	virtual void OnDeactivate( IHammerDocument * /*pDoc*/ ) {}
	virtual bool CanDeactivate( IHammerDocument * /*pDoc*/ ) { return true; }
	// OnMouseMove3D every frame, at most 60 a second, even when the mouse holds still
	virtual bool ContinuousMouse() { return false; }

	virtual bool OnContextMenu3D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnLMouseDown3D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnLMouseUp3D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnLMouseDblClk3D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnRMouseDown3D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnRMouseUp3D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnMouseMove3D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnMouseWheel3D( IHammerView * /*pView*/, unsigned /*nFlags*/, int /*nDelta*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	// nChar: Win32 virtual key codes
	virtual bool OnKeyDown3D( IHammerView * /*pView*/, unsigned /*nChar*/, unsigned /*nRepCnt*/, unsigned /*nFlags*/ ) { return false; }
	virtual bool OnKeyUp3D( IHammerView * /*pView*/, unsigned /*nChar*/, unsigned /*nRepCnt*/, unsigned /*nFlags*/ ) { return false; }
	virtual bool OnChar3D( IHammerView * /*pView*/, unsigned /*nChar*/, unsigned /*nRepCnt*/, unsigned /*nFlags*/ ) { return false; }

	virtual bool OnContextMenu2D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnLMouseDown2D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnLMouseUp2D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnLMouseDblClk2D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnRMouseDown2D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnRMouseUp2D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnMouseMove2D( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnMouseWheel2D( IHammerView * /*pView*/, unsigned /*nFlags*/, int /*nDelta*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnKeyDown2D( IHammerView * /*pView*/, unsigned /*nChar*/, unsigned /*nRepCnt*/, unsigned /*nFlags*/ ) { return false; }
	virtual bool OnKeyUp2D( IHammerView * /*pView*/, unsigned /*nChar*/, unsigned /*nRepCnt*/, unsigned /*nFlags*/ ) { return false; }
	virtual bool OnChar2D( IHammerView * /*pView*/, unsigned /*nChar*/, unsigned /*nRepCnt*/, unsigned /*nFlags*/ ) { return false; }

	virtual bool OnContextMenuLogical( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnLMouseDownLogical( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnLMouseUpLogical( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnLMouseDblClkLogical( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnRMouseDownLogical( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnRMouseUpLogical( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnMouseMoveLogical( IHammerView * /*pView*/, unsigned /*nFlags*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnMouseWheelLogical( IHammerView * /*pView*/, unsigned /*nFlags*/, int /*nDelta*/, const HammerVector2D & /*vPoint*/ ) { return false; }
	virtual bool OnKeyDownLogical( IHammerView * /*pView*/, unsigned /*nChar*/, unsigned /*nRepCnt*/, unsigned /*nFlags*/ ) { return false; }
	virtual bool OnKeyUpLogical( IHammerView * /*pView*/, unsigned /*nChar*/, unsigned /*nRepCnt*/, unsigned /*nFlags*/ ) { return false; }
	virtual bool OnCharLogical( IHammerView * /*pView*/, unsigned /*nChar*/, unsigned /*nRepCnt*/, unsigned /*nFlags*/ ) { return false; }

	virtual void RenderTool2D( IHammerRender * /*pRender*/ ) {}
	virtual void RenderTool3D( IHammerRender * /*pRender*/ ) {}
	virtual void RenderToolLogical( IHammerRender * /*pRender*/ ) {}
};


//-----------------------------------------------------------------------------
// Panels: retained widgets, laid out like VGUI
//
// Classes: "Frame" (a window, the only kind without a parent), "Label", "Button", "CheckButton",
// "TextEntry", "Slider", "ComboBox", "ListPanel".
//
// LoadControlSettings takes a VGUI style .res layout, one block per control:
//
//     "Layout"
//     {
//         "Radius"
//         {
//             "ControlName"	"Slider"
//             "xpos"	"8"		"ypos"	"32"	"wide"	"160"	"tall"	"20"
//             "min"	"1"		"max"	"512"
//             "command"	"radius"
//         }
//     }
//
// Keys: ControlName, xpos, ypos, wide, tall, visible, enabled, labelText, command, min, max, value,
// items (';' separated, ComboBox and ListPanel). A control without xpos/ypos goes below the one before.
// Positions and sizes are in pixels, relative to the parent.
//-----------------------------------------------------------------------------

class IHammerPanelListener
{
public:
	// a Button was pressed, or Enter in a TextEntry: the control's command
	virtual void OnCommand( IHammerPanel * /*pPanel*/, const char * /*pszCommand*/ ) {}
	// a CheckButton, Slider, ComboBox, ListPanel or TextEntry changed
	virtual void OnValueChanged( IHammerPanel * /*pPanel*/ ) {}
	// a Frame's close button
	virtual void OnClose( IHammerPanel * /*pFrame*/ ) {}
};

class IHammerPanel
{
public:
	virtual const char *GetName() = 0;
	virtual const char *GetClassName() = 0;
	virtual IHammerPanel *GetParent() = 0;
	virtual int GetChildCount() = 0;
	virtual IHammerPanel *GetChild( int nIndex ) = 0;
	// searches the whole tree below this panel
	virtual IHammerPanel *FindChild( const char *pszName ) = 0;

	virtual void SetPos( int x, int y ) = 0;
	virtual void GetPos( int &x, int &y ) = 0;
	virtual void SetSize( int nWide, int nTall ) = 0;
	virtual void GetSize( int &nWide, int &nTall ) = 0;
	virtual void SetVisible( bool bVisible ) = 0;
	virtual bool IsVisible() = 0;
	virtual void SetEnabled( bool bEnabled ) = 0;
	virtual bool IsEnabled() = 0;

	// a Frame's title, a Label's, Button's or CheckButton's label, a TextEntry's text
	virtual void SetText( const char *pszText ) = 0;
	virtual int GetText( char *pszBuffer, int nBufferSize ) = 0;
	virtual void SetCommand( const char *pszCommand ) = 0;

	// CheckButton 0/1, Slider value, ComboBox/ListPanel selected item (-1 none)
	virtual void SetValue( float flValue ) = 0;
	virtual float GetValue() = 0;
	virtual void SetRange( float flMin, float flMax ) = 0;

	// ComboBox and ListPanel
	virtual int AddItem( const char *pszText ) = 0;
	virtual void RemoveAllItems() = 0;
	virtual int GetItemCount() = 0;
	virtual int GetItemText( int nIndex, char *pszBuffer, int nBufferSize ) = 0;

	// creates the children of a .res layout (see above), false if the text doesn't parse
	virtual bool LoadControlSettings( const char *pszResText ) = 0;
	// notifications from this panel and its children
	virtual void SetListener( IHammerPanelListener *pListener ) = 0;

	// removes the panel and its children
	virtual void DeletePanel() = 0;
};


//-----------------------------------------------------------------------------
// Hammer, for the extension
//-----------------------------------------------------------------------------

class IHammerHost
{
public:
	virtual void Msg( HammerMessageLevel_t eLevel, const char *pszText ) = 0;

	// the running game configuration
	virtual const char *GetConfigName() = 0;
	virtual const char *GetGameDirectory() = 0;		// where gameinfo.txt is
	virtual const char *GetGameExeDirectory() = 0;	// the game's install

	// Tools get a tool palette button and work in every map. Call from Init.
	virtual void RegisterTool( IHammerTool *pTool, const HammerToolInfo &info ) = 0;
	virtual void ActivateTool( IHammerTool *pTool ) = 0;
	virtual IHammerTool *GetActiveTool() = 0;

	// Call from Init.
	virtual void RegisterVMFHandler( IHammerVMFHandler *pHandler ) = 0;

	virtual IHammerDocument *GetActiveDocument() = 0;
	virtual void RedrawAllViews() = 0;

	// pParent NULL for a Frame. Frames start hidden.
	virtual IHammerPanel *CreatePanel( const char *pszClassName, IHammerPanel *pParent, const char *pszName ) = 0;
};


//-----------------------------------------------------------------------------
// The extension, for Hammer
//-----------------------------------------------------------------------------

class IHammerExtension
{
public:
	// false refuses to load, the configuration runs without the extension
	virtual bool Init( IHammerHost *pHost ) = 0;
	virtual void Shutdown() = 0;

	virtual void OnDocumentOpened( IHammerDocument * /*pDoc*/ ) {}
	virtual void OnDocumentClosed( IHammerDocument * /*pDoc*/ ) {}
	// pDoc NULL when no map is open
	virtual void OnActiveDocumentChanged( IHammerDocument * /*pDoc*/ ) {}
};

#endif // IHAMMEREXTENSION_H
