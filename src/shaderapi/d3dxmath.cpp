#include "d3dxmath.h"

#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <float.h>
#include <windows.h>

D3DXMATH_NS_BEGIN

// d3dx's SSE normalize, 1/len clamped so a zero vector comes out zero
static float SafeRecip( float len )
{
	float inv = 1.0f / len;
	return inv < FLT_MAX ? inv : FLT_MAX;
}

// d3dx uses msvcrt's sinf/cosf, ours can differ in the last bit
typedef float( __cdecl *CrtFloatFn_t )( float );
static CrtFloatFn_t CrtFn( const char *name, CrtFloatFn_t fallback )
{
	HMODULE h = LoadLibraryA( "msvcrt.dll" );
	CrtFloatFn_t fn = h ? (CrtFloatFn_t)GetProcAddress( h, name ) : nullptr;
	return fn ? fn : fallback;
}

static float FallbackSinf( float x ) { return sinf( x ); }
static float FallbackCosf( float x ) { return cosf( x ); }

static float CrtSinf( float x )
{
	static CrtFloatFn_t fn = CrtFn( "sinf", FallbackSinf );
	return fn( x );
}

static float CrtCosf( float x )
{
	static CrtFloatFn_t fn = CrtFn( "cosf", FallbackCosf );
	return fn( x );
}

D3DXMATRIX::D3DXMATRIX( const float *p )
{
	memcpy( m, p, sizeof( m ) );
}

D3DXMATRIX D3DXMATRIX::operator*( const D3DXMATRIX &o ) const
{
	D3DXMATRIX r;
	D3DXMatrixMultiply( &r, this, &o );
	return r;
}

D3DXMATRIX &D3DXMATRIX::operator*=( const D3DXMATRIX &o )
{
	D3DXMatrixMultiply( this, this, &o );
	return *this;
}

bool D3DXMATRIX::operator==( const D3DXMATRIX &o ) const
{
	for ( int i = 0; i < 16; i++ )
	{
		if ( ( &_11 )[i] != ( &o._11 )[i] )
			return false;
	}
	return true;
}

D3DXMATRIX *D3DXMatrixIdentity( D3DXMATRIX *pOut )
{
	memset( pOut->m, 0, sizeof( pOut->m ) );
	pOut->_11 = pOut->_22 = pOut->_33 = pOut->_44 = 1.0f;
	return pOut;
}

D3DXMATRIX *D3DXMatrixMultiply( D3DXMATRIX *pOut, const D3DXMATRIX *a, const D3DXMATRIX *b )
{
	D3DXMATRIX r;
	for ( int i = 0; i < 4; i++ )
	{
		for ( int j = 0; j < 4; j++ )
			r.m[i][j] = a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] + a->m[i][2] * b->m[2][j] + a->m[i][3] * b->m[3][j];
	}
	*pOut = r;
	return pOut;
}

D3DXMATRIX *D3DXMatrixTranspose( D3DXMATRIX *pOut, const D3DXMATRIX *pM )
{
	D3DXMATRIX r;
	for ( int i = 0; i < 4; i++ )
	{
		for ( int j = 0; j < 4; j++ )
			r.m[i][j] = pM->m[j][i];
	}
	*pOut = r;
	return pOut;
}

// Lifted from d3dx9_42's x64 code, the op order is what makes it bit exact
D3DXMATRIX *D3DXMatrixInverse( D3DXMATRIX *pOut, float *pDeterminant, const D3DXMATRIX *pM )
{
	const float *m = &pM->_11;
	float *o = &pOut->_11;
	float stk[80];
	float t1 = m[4];
	float t2 = m[5];
	float t3 = m[3];
	float t4 = t2 * m[0];
	float t5 = m[7];
	float t6 = m[15];
	float t7 = m[2];
	float t8 = m[14];
	float t9 = m[11];
	float t10 = m[9];
	float t11 = m[13];
	float t12 = m[10];
	float t13 = t11 * m[0];
	float t14 = m[1];
	float t15 = t10 * m[0];
	float t16 = t10 * m[4];
	float t17 = t11 * m[4];
	float t18 = t1 * t14;
	float t19 = t4 - t18;
	float t20 = m[8];
	float t21 = t20 * t14;
	float t22 = t15 - t21;
	float t23 = m[12];
	float t24 = t23 * t14;
	float t25 = t13 - t24;
	float t26 = m[8];
	float t27 = t26 * m[5];
	stk[62] = t25;
	float t28 = t16 - t27;
	float t29 = m[12];
	float t30 = t11 * m[8];
	float t31 = t29 * m[5];
	float t32 = t17 - t31;
	float t33 = m[12];
	float t34 = t33 * t10;
	float t35 = t30 - t34;
	float t36 = m[6];
	stk[66] = t35;
	stk[64] = t36;
	float t37 = t36 * t22;
	float t38 = t7 * t28;
	float t39 = t38 - t37;
	stk[13] = t39;
	float t40 = stk[13];
	float t41 = t12 * t19;
	float t42 = t40 + t41;
	float t43 = stk[64];
	float t44 = t43 * stk[62];
	stk[13] = t42;
	float t45 = t8 * t19;
	float t46 = t44 - t45;
	stk[12] = t46;
	float t47 = stk[12];
	float t48 = t7 * t32;
	float t49 = t47 - t48;
	stk[12] = t49;
	float t50 = t7 * stk[66];
	float t51 = t12 * stk[62];
	float t52 = t50 - t51;
	stk[11] = t52;
	float t53 = stk[11];
	float t54 = t8 * t22;
	float t55 = t53 + t54;
	stk[11] = t55;
	float t56 = t12 * t32;
	float t57 = t8 * t28;
	float t58 = t56 - t57;
	stk[10] = t58;
	float t59 = stk[64];
	float t60 = stk[10];
	float t61 = t59 * stk[66];
	float t62 = t60 - t61;
	float t63 = t22 * t6;
	stk[10] = t62;
	float t64 = t22 * t5;
	float t65 = t19 * t9;
	float t66 = t19 * t6;
	float t67 = t64 - t65;
	stk[9] = t67;
	float t68 = stk[9];
	float t69 = t28 * t6;
	float t70 = t28 * t3;
	float t71 = t68 - t70;
	float t72 = stk[62];
	stk[9] = t71;
	float t73 = t32 * t9;
	float t74 = t32 * t3;
	stk[8] = t74;
	float t75 = stk[8];
	float t76 = t72 * t5;
	float t77 = t75 - t76;
	float t78 = stk[62];
	float t79 = t77 + t66;
	float t80 = stk[66];
	float t81 = t78 * t9;
	stk[8] = t79;
	float t82 = t81 - t63;
	float t83 = stk[64];
	float t84 = t80 * t5;
	float t85 = t80 * t3;
	float t86 = t82 - t85;
	float t87 = t84 - t73;
	float t88 = t83 * t3;
	float t89 = t7 * t5;
	float t90 = t89 - t88;
	float t91 = t87 + t69;
	stk[62] = t86;
	float t92 = t12 * t3;
	stk[66] = t91;
	float t93 = t7 * t6;
	float t94 = t7 * t9;
	float t95 = t94 - t92;
	float t96 = t8 * t3;
	float t97 = t83 * t6;
	float t98 = t93 - t96;
	float t99 = t12 * t5;
	float t100 = t83 * t9;
	float t101 = t12 * t6;
	float t102 = t100 - t99;
	float t103 = t8 * t5;
	float t104 = t8 * t9;
	float t105 = t97 - t103;
	float t106 = m[4];
	float t107 = t101 - t104;
	float t108 = t90 * t10;
	float t109 = t95 * m[5];
	float t110 = t102 * t14;
	float t111 = t105 * t14;
	float t112 = t109 - t108;
	float t113 = t112 - t110;
	float t114 = t98 * m[5];
	float t115 = t107 * m[5];
	float t116 = t90 * t11;
	float t117 = t111 - t114;
	float t118 = t117 + t116;
	float t119 = t95 * t11;
	float t120 = t107 * t14;
	float t121 = t98 * t10;
	float t122 = m[8];
	float t123 = t121 - t119;
	float t124 = t123 - t120;
	float t125 = t105 * t10;
	float t126 = t102 * m[0];
	float t127 = t102 * t11;
	float t128 = t115 - t125;
	float t129 = t128 + t127;
	float t130 = t95 * t106;
	float t131 = t90 * t122;
	float t132 = t98 * t106;
	float t133 = t126 - t130;
	float t134 = t133 + t131;
	float t135 = m[12];
	float t136 = t105 * m[0];
	float t137 = t90 * t135;
	float t138 = t95 * t135;
	float t139 = t132 - t137;
	float t140 = t139 - t136;
	float t141 = t107 * m[0];
	float t142 = t113 * t135;
	float t143 = t102 * t135;
	float t144 = t105 * t122;
	float t145 = t98 * t122;
	float t146 = t124 * t106;
	float t147 = t141 - t145;
	float t148 = t144 - t143;
	float t149 = t147 + t138;
	float t150 = t107 * t106;
	stk[64] = t149;
	float t151 = t148 - t150;
	float t152 = t118 * t122;
	float t153 = t142 + t152;
	float t154 = t153 + t146;
	float t155 = t129 * m[0];
	float t156 = t154 + t155;
	if ( pDeterminant )
		*pDeterminant = t156;
	if ( t156 == 0.0f )
		return nullptr;
	float t157 = 1.0f / t156;
	if ( !_finite( t157 ) )
		return nullptr;
	float t158 = t129 * t157;
	float t159 = t157 * stk[64];
	float t160 = t157 * t151;
	float t161 = t124 * t157;
	o[0] = t158;
	o[4] = t160;
	o[1] = t161;
	o[5] = t159;
	float t162 = t157 * t140;
	float t163 = t118 * t157;
	float t164 = t113 * t157;
	o[6] = t162;
	float t165 = stk[66];
	o[2] = t163;
	float t166 = t165 * t157;
	float t167 = t157 * t134;
	o[3] = t164;
	o[8] = t166;
	float t168 = stk[62];
	o[7] = t167;
	float t169 = t168 * t157;
	o[9] = t169;
	float t170 = stk[8];
	float t171 = t170 * t157;
	o[10] = t171;
	float t172 = stk[9];
	float t173 = t172 * t157;
	o[11] = t173;
	float t174 = stk[10];
	float t175 = t174 * t157;
	o[12] = t175;
	float t176 = stk[11];
	float t177 = t176 * t157;
	o[13] = t177;
	float t178 = stk[12];
	float t179 = t178 * t157;
	o[14] = t179;
	float t180 = stk[13];
	float t181 = t180 * t157;
	o[15] = t181;

	return pOut;
}

D3DXMATRIX *D3DXMatrixTranslation( D3DXMATRIX *pOut, float x, float y, float z )
{
	D3DXMatrixIdentity( pOut );
	pOut->_41 = x;
	pOut->_42 = y;
	pOut->_43 = z;
	return pOut;
}

D3DXMATRIX *D3DXMatrixScaling( D3DXMATRIX *pOut, float sx, float sy, float sz )
{
	D3DXMatrixIdentity( pOut );
	pOut->_11 = sx;
	pOut->_22 = sy;
	pOut->_33 = sz;
	return pOut;
}

D3DXMATRIX *D3DXMatrixRotationAxis( D3DXMATRIX *pOut, const D3DXVECTOR3 *pV, float angle )
{
	float s = CrtSinf( angle ), c = CrtCosf( angle );
	float cdiff = 1.0f - c;
	D3DXVECTOR3 v;
	D3DXVec3Normalize( &v, pV );
	float x = v.x, y = v.y, z = v.z;

	pOut->_11 = x * x * cdiff + c;
	pOut->_12 = z * s + y * x * cdiff;
	pOut->_13 = z * x * cdiff - y * s;
	pOut->_14 = 0.0f;
	pOut->_21 = y * x * cdiff - z * s;
	pOut->_22 = y * y * cdiff + c;
	pOut->_23 = x * s + z * y * cdiff;
	pOut->_24 = 0.0f;
	pOut->_31 = y * s + z * x * cdiff;
	pOut->_32 = z * y * cdiff - x * s;
	pOut->_33 = z * z * cdiff + c;
	pOut->_34 = 0.0f;
	pOut->_41 = pOut->_42 = pOut->_43 = 0.0f;
	pOut->_44 = 1.0f;
	return pOut;
}

D3DXMATRIX *D3DXMatrixOrthoOffCenterRH( D3DXMATRIX *pOut, float l, float r, float b, float t, float zn, float zf )
{
	D3DXMatrixIdentity( pOut );
	float iw = 1.0f / ( r - l ), ih = 1.0f / ( t - b ), iz = 1.0f / ( zn - zf );
	pOut->_11 = iw * 2.0f;
	pOut->_22 = ih * 2.0f;
	pOut->_33 = iz;
	pOut->_41 = -( ( l + r ) * iw );
	pOut->_42 = -( ( b + t ) * ih );
	pOut->_43 = iz * zn;
	return pOut;
}

D3DXMATRIX *D3DXMatrixOrthoOffCenterLH( D3DXMATRIX *pOut, float l, float r, float b, float t, float zn, float zf )
{
	D3DXMatrixIdentity( pOut );
	float iw = 1.0f / ( r - l ), ih = 1.0f / ( t - b ), iz = 1.0f / ( zf - zn );
	pOut->_11 = iw * 2.0f;
	pOut->_22 = ih * 2.0f;
	pOut->_33 = iz;
	pOut->_41 = -( ( l + r ) * iw );
	pOut->_42 = -( ( b + t ) * ih );
	pOut->_43 = -( iz * zn );
	return pOut;
}

D3DXMATRIX *D3DXMatrixPerspectiveRH( D3DXMATRIX *pOut, float w, float h, float zn, float zf )
{
	D3DXMatrixIdentity( pOut );
	float zn2 = zn * 2.0f;
	pOut->_11 = zn2 / w;
	pOut->_22 = zn2 / h;
	pOut->_33 = zf / ( zn - zf );
	pOut->_34 = -1.0f;
	pOut->_43 = pOut->_33 * zn;
	pOut->_44 = 0.0f;
	return pOut;
}

D3DXMATRIX *D3DXMatrixPerspectiveOffCenterRH( D3DXMATRIX *pOut, float l, float r, float b, float t, float zn, float zf )
{
	D3DXMatrixIdentity( pOut );
	float zn2 = zn * 2.0f;
	float iw = 1.0f / ( r - l ), ih = 1.0f / ( t - b );
	pOut->_11 = zn2 * iw;
	pOut->_22 = zn2 * ih;
	pOut->_31 = ( l + r ) * iw;
	pOut->_32 = ( b + t ) * ih;
	pOut->_33 = zf / ( zn - zf );
	pOut->_34 = -1.0f;
	pOut->_43 = pOut->_33 * zn;
	pOut->_44 = 0.0f;
	return pOut;
}

D3DXPLANE *D3DXPlaneNormalize( D3DXPLANE *pOut, const D3DXPLANE *pP )
{
	float inv = SafeRecip( sqrtf( ( pP->a * pP->a + pP->b * pP->b ) + pP->c * pP->c ) );
	D3DXPLANE p = *pP;
	pOut->a = inv * p.a;
	pOut->b = inv * p.b;
	pOut->c = inv * p.c;
	pOut->d = inv * p.d;
	return pOut;
}

D3DXPLANE *D3DXPlaneTransform( D3DXPLANE *pOut, const D3DXPLANE *pP, const D3DXMATRIX *pM )
{
	D3DXPLANE p = *pP;
	pOut->a = pM->_11 * p.a + pM->_21 * p.b + pM->_31 * p.c + pM->_41 * p.d;
	pOut->b = pM->_12 * p.a + pM->_22 * p.b + pM->_32 * p.c + pM->_42 * p.d;
	pOut->c = pM->_13 * p.a + pM->_23 * p.b + pM->_33 * p.c + pM->_43 * p.d;
	pOut->d = pM->_14 * p.a + pM->_24 * p.b + pM->_34 * p.c + pM->_44 * p.d;
	return pOut;
}

D3DXVECTOR4 *D3DXVec4Transform( D3DXVECTOR4 *pOut, const D3DXVECTOR4 *pV, const D3DXMATRIX *pM )
{
	D3DXVECTOR4 v = *pV;
	pOut->x = pM->_11 * v.x + pM->_21 * v.y + pM->_31 * v.z + pM->_41 * v.w;
	pOut->y = pM->_12 * v.x + pM->_22 * v.y + pM->_32 * v.z + pM->_42 * v.w;
	pOut->z = pM->_13 * v.x + pM->_23 * v.y + pM->_33 * v.z + pM->_43 * v.w;
	pOut->w = pM->_14 * v.x + pM->_24 * v.y + pM->_34 * v.z + pM->_44 * v.w;
	return pOut;
}

D3DXVECTOR4 *D3DXVec4Normalize( D3DXVECTOR4 *pOut, const D3DXVECTOR4 *pV )
{
	float inv = SafeRecip( sqrtf( ( pV->x * pV->x + pV->y * pV->y ) + ( pV->z * pV->z + pV->w * pV->w ) ) );
	D3DXVECTOR4 v = *pV;
	pOut->x = v.x * inv;
	pOut->y = v.y * inv;
	pOut->z = v.z * inv;
	pOut->w = v.w * inv;
	return pOut;
}

D3DXVECTOR3 *D3DXVec3Normalize( D3DXVECTOR3 *pOut, const D3DXVECTOR3 *pV )
{
	// each lane sums the squares in its own order
	float xx = pV->x * pV->x, yy = pV->y * pV->y, zz = pV->z * pV->z;
	D3DXVECTOR3 v = *pV;
	pOut->x = v.x * SafeRecip( sqrtf( ( yy + xx ) + zz ) );
	pOut->y = v.y * SafeRecip( sqrtf( ( zz + yy ) + xx ) );
	pOut->z = v.z * SafeRecip( sqrtf( ( xx + zz ) + yy ) );
	return pOut;
}

D3DXVECTOR3 *D3DXVec3TransformCoord( D3DXVECTOR3 *pOut, const D3DXVECTOR3 *pV, const D3DXMATRIX *pM )
{
	D3DXVECTOR3 v = *pV;
	float w = pM->_14 * v.x + pM->_24 * v.y + pM->_34 * v.z + pM->_44;
	pOut->x = ( pM->_11 * v.x + pM->_21 * v.y + pM->_31 * v.z + pM->_41 ) / w;
	pOut->y = ( pM->_12 * v.x + pM->_22 * v.y + pM->_32 * v.z + pM->_42 ) / w;
	pOut->z = ( pM->_13 * v.x + pM->_23 * v.y + pM->_33 * v.z + pM->_43 ) / w;
	return pOut;
}

D3DXVECTOR3 *D3DXVec3Subtract( D3DXVECTOR3 *pOut, const D3DXVECTOR3 *pV1, const D3DXVECTOR3 *pV2 )
{
	pOut->x = pV1->x - pV2->x;
	pOut->y = pV1->y - pV2->y;
	pOut->z = pV1->z - pV2->z;
	return pOut;
}

CD3DXMatrixStack::CD3DXMatrixStack()
{
	m_nTop = 0;
	m_nSize = 16;
	m_nRef = 1;
	m_pStack = (D3DXMATRIX *)malloc( m_nSize * sizeof( D3DXMATRIX ) );
	D3DXMatrixIdentity( &m_pStack[0] );
}

CD3DXMatrixStack::~CD3DXMatrixStack()
{
	free( m_pStack );
}

unsigned long CD3DXMatrixStack::Release()
{
	unsigned long n = --m_nRef;
	if ( !n )
		delete this;
	return n;
}

long CD3DXMatrixStack::Pop()
{
	if ( m_nTop )
		m_nTop--;
	return 0;
}

long CD3DXMatrixStack::Push()
{
	if ( m_nTop + 1 >= m_nSize )
	{
		m_nSize *= 2;
		m_pStack = (D3DXMATRIX *)realloc( m_pStack, m_nSize * sizeof( D3DXMATRIX ) );
	}
	m_pStack[m_nTop + 1] = m_pStack[m_nTop];
	m_nTop++;
	return 0;
}

long CD3DXMatrixStack::LoadIdentity()
{
	D3DXMatrixIdentity( GetTop() );
	return 0;
}

long CD3DXMatrixStack::LoadMatrix( const D3DXMATRIX *pM )
{
	*GetTop() = *pM;
	return 0;
}

long CD3DXMatrixStack::MultMatrix( const D3DXMATRIX *pM )
{
	D3DXMatrixMultiply( GetTop(), GetTop(), pM );
	return 0;
}

long CD3DXMatrixStack::MultMatrixLocal( const D3DXMATRIX *pM )
{
	D3DXMatrixMultiply( GetTop(), pM, GetTop() );
	return 0;
}

long CD3DXMatrixStack::RotateAxis( const D3DXVECTOR3 *pV, float angle )
{
	D3DXMATRIX r;
	D3DXMatrixRotationAxis( &r, pV, angle );
	return MultMatrix( &r );
}

long CD3DXMatrixStack::RotateAxisLocal( const D3DXVECTOR3 *pV, float angle )
{
	D3DXMATRIX r;
	D3DXMatrixRotationAxis( &r, pV, angle );
	return MultMatrixLocal( &r );
}

long CD3DXMatrixStack::Scale( float x, float y, float z )
{
	D3DXMATRIX s;
	D3DXMatrixScaling( &s, x, y, z );
	return MultMatrix( &s );
}

long CD3DXMatrixStack::ScaleLocal( float x, float y, float z )
{
	D3DXMATRIX s;
	D3DXMatrixScaling( &s, x, y, z );
	return MultMatrixLocal( &s );
}

long CD3DXMatrixStack::Translate( float x, float y, float z )
{
	D3DXMATRIX t;
	D3DXMatrixTranslation( &t, x, y, z );
	return MultMatrix( &t );
}

long CD3DXMatrixStack::TranslateLocal( float x, float y, float z )
{
	D3DXMATRIX t;
	D3DXMatrixTranslation( &t, x, y, z );
	return MultMatrixLocal( &t );
}

long D3DXCreateMatrixStack( unsigned long flags, ID3DXMatrixStack **ppStack )
{
	*ppStack = new CD3DXMatrixStack;
	return 0;
}

D3DXMATH_NS_END
