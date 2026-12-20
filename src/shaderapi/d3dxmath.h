// Clones of the D3DX math the shaderapi uses, so results match shaderapidx9 bit for bit
// without loading d3dx9.

#pragma once

#include <windows.h>
#include <d3d9types.h>

#ifndef D3DXMATH_NS
#define D3DXMATH_NS_BEGIN
#define D3DXMATH_NS_END
#else
#define D3DXMATH_NS_BEGIN namespace D3DXMATH_NS {
#define D3DXMATH_NS_END }
#endif

D3DXMATH_NS_BEGIN

struct D3DXVECTOR2
{
	float x, y;
	operator float *() { return &x; }
	operator const float *() const { return &x; }
};

struct D3DXVECTOR3
{
	float x, y, z;
	D3DXVECTOR3() {}
	D3DXVECTOR3( float fx, float fy, float fz ) : x( fx ), y( fy ), z( fz ) {}
	operator float *() { return &x; }
	operator const float *() const { return &x; }
};

struct D3DXVECTOR4
{
	float x, y, z, w;
	D3DXVECTOR4() {}
	D3DXVECTOR4( float fx, float fy, float fz, float fw ) : x( fx ), y( fy ), z( fz ), w( fw ) {}
	operator float *() { return &x; }
	operator const float *() const { return &x; }
};

struct D3DXPLANE
{
	float a, b, c, d;
	D3DXPLANE() {}
	D3DXPLANE( float fa, float fb, float fc, float fd ) : a( fa ), b( fb ), c( fc ), d( fd ) {}
	operator float *() { return &a; }
	operator const float *() const { return &a; }
};

struct D3DXMATRIX : public ::D3DMATRIX
{
	D3DXMATRIX() {}
	explicit D3DXMATRIX( const float *p );
	float &operator()( int r, int c ) { return m[r][c]; }
	float operator()( int r, int c ) const { return m[r][c]; }
	operator float *() { return &_11; }
	operator const float *() const { return &_11; }
	D3DXMATRIX operator*( const D3DXMATRIX &o ) const;
	D3DXMATRIX &operator*=( const D3DXMATRIX &o );
	bool operator==( const D3DXMATRIX &o ) const;
	bool operator!=( const D3DXMATRIX &o ) const { return !( *this == o ); }
};

D3DXMATRIX *D3DXMatrixIdentity( D3DXMATRIX *pOut );
D3DXMATRIX *D3DXMatrixMultiply( D3DXMATRIX *pOut, const D3DXMATRIX *pM1, const D3DXMATRIX *pM2 );
D3DXMATRIX *D3DXMatrixTranspose( D3DXMATRIX *pOut, const D3DXMATRIX *pM );
D3DXMATRIX *D3DXMatrixInverse( D3DXMATRIX *pOut, float *pDeterminant, const D3DXMATRIX *pM );
D3DXMATRIX *D3DXMatrixTranslation( D3DXMATRIX *pOut, float x, float y, float z );
D3DXMATRIX *D3DXMatrixScaling( D3DXMATRIX *pOut, float sx, float sy, float sz );
D3DXMATRIX *D3DXMatrixRotationAxis( D3DXMATRIX *pOut, const D3DXVECTOR3 *pV, float angle );
D3DXMATRIX *D3DXMatrixOrthoOffCenterRH( D3DXMATRIX *pOut, float l, float r, float b, float t, float zn, float zf );
D3DXMATRIX *D3DXMatrixOrthoOffCenterLH( D3DXMATRIX *pOut, float l, float r, float b, float t, float zn, float zf );
D3DXMATRIX *D3DXMatrixPerspectiveRH( D3DXMATRIX *pOut, float w, float h, float zn, float zf );
D3DXMATRIX *D3DXMatrixPerspectiveOffCenterRH( D3DXMATRIX *pOut, float l, float r, float b, float t, float zn, float zf );

D3DXPLANE *D3DXPlaneNormalize( D3DXPLANE *pOut, const D3DXPLANE *pP );
D3DXPLANE *D3DXPlaneTransform( D3DXPLANE *pOut, const D3DXPLANE *pP, const D3DXMATRIX *pM );
D3DXVECTOR4 *D3DXVec4Transform( D3DXVECTOR4 *pOut, const D3DXVECTOR4 *pV, const D3DXMATRIX *pM );
D3DXVECTOR4 *D3DXVec4Normalize( D3DXVECTOR4 *pOut, const D3DXVECTOR4 *pV );
D3DXVECTOR3 *D3DXVec3Normalize( D3DXVECTOR3 *pOut, const D3DXVECTOR3 *pV );
D3DXVECTOR3 *D3DXVec3TransformCoord( D3DXVECTOR3 *pOut, const D3DXVECTOR3 *pV, const D3DXMATRIX *pM );
D3DXVECTOR3 *D3DXVec3Subtract( D3DXVECTOR3 *pOut, const D3DXVECTOR3 *pV1, const D3DXVECTOR3 *pV2 );

// inline in d3dx9math.inl, so plain C order
inline float D3DXVec3Dot( const D3DXVECTOR3 *pV1, const D3DXVECTOR3 *pV2 )
{
	return pV1->x * pV2->x + pV1->y * pV2->y + pV1->z * pV2->z;
}

inline D3DXVECTOR3 *D3DXVec3Cross( D3DXVECTOR3 *pOut, const D3DXVECTOR3 *pV1, const D3DXVECTOR3 *pV2 )
{
	D3DXVECTOR3 v;
	v.x = pV1->y * pV2->z - pV1->z * pV2->y;
	v.y = pV1->z * pV2->x - pV1->x * pV2->z;
	v.z = pV1->x * pV2->y - pV1->y * pV2->x;
	*pOut = v;
	return pOut;
}

// ID3DXMatrixStack, minus COM
class CD3DXMatrixStack
{
public:
	CD3DXMatrixStack();
	~CD3DXMatrixStack();

	unsigned long AddRef() { return ++m_nRef; }
	unsigned long Release();

	long Pop();
	long Push();
	long LoadIdentity();
	long LoadMatrix( const D3DXMATRIX *pM );
	long MultMatrix( const D3DXMATRIX *pM );
	long MultMatrixLocal( const D3DXMATRIX *pM );
	long RotateAxis( const D3DXVECTOR3 *pV, float angle );
	long RotateAxisLocal( const D3DXVECTOR3 *pV, float angle );
	long Scale( float x, float y, float z );
	long ScaleLocal( float x, float y, float z );
	long Translate( float x, float y, float z );
	long TranslateLocal( float x, float y, float z );
	D3DXMATRIX *GetTop() { return &m_pStack[m_nTop]; }

private:
	D3DXMATRIX *m_pStack;
	unsigned int m_nTop, m_nSize;
	unsigned long m_nRef;
};

typedef CD3DXMatrixStack ID3DXMatrixStack;
typedef CD3DXMatrixStack *LPD3DXMATRIXSTACK;

long D3DXCreateMatrixStack( unsigned long flags, ID3DXMatrixStack **ppStack );

D3DXMATH_NS_END
