#include "quality.h"

#include <string.h>

static const QualityPick_t s_Picks[] =
{
	//						small	middle	big
	// 0 is all of it
	{ "gmx_view_distance",	{ 8.0f,	0.0f,	0.0f } },
	{ "gmx_mesh_detail",	{ 0.5f,	1.0f,	1.0f } },
	{ "gmx_sun_quality",	{ 1.0f,	2.0f,	2.0f } },
	{ "gmx_lamp_shadows",	{ 0.0f,	4.0f,	8.0f } },
	{ "gmx_sky_quality",	{ 1.0f,	2.0f,	2.0f } },
	{ "gmx_water_quality",	{ 1.0f,	2.0f,	2.0f } },
	{ "gmx_detail_distance", { 0.5f, 1.0f,	1.0f } },
};

QualityCard_t QualityCard( long long nMemory, bool bIntegrated )
{
	// drivers keep a bit of a card's memory: a 4 GB one says 3.9, an 8 GB one 7.9
	const long long GB = 1ll << 30;
	if ( bIntegrated || nMemory < 7 * GB / 2 )
		return QUALITY_CARD_SMALL;
	return nMemory < 7 * GB ? QUALITY_CARD_MIDDLE : QUALITY_CARD_BIG;
}

float QualityKept( QualityCard_t card )
{
	return card == QUALITY_CARD_SMALL ? 0.25f : card == QUALITY_CARD_MIDDLE ? 0.5f : 1.0f;
}

const QualityPick_t *QualityPicks( int &nCount )
{
	nCount = (int)( sizeof( s_Picks ) / sizeof( s_Picks[0] ) );
	return s_Picks;
}

const QualityPick_t *QualityPickFor( const char *pSetting )
{
	for ( const QualityPick_t &pick : s_Picks )
	{
		if ( !strcmp( pick.pSetting, pSetting ) )
			return &pick;
	}
	return nullptr;
}
