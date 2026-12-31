#ifndef QUALITY_H
#define QUALITY_H

// What gmx_automatic_quality picks for a card, from its own memory in bytes and whether it's a processor's
enum QualityCard_t
{
	QUALITY_CARD_SMALL,
	QUALITY_CARD_MIDDLE,
	QUALITY_CARD_BIG,
	QUALITY_CARDS,
};

struct QualityPick_t
{
	const char *pSetting;
	float flValues[QUALITY_CARDS];
};

QualityCard_t QualityCard( long long nMemory, bool bIntegrated );
// How much of what isn't in view a card keeps, of what a big one does
float QualityKept( QualityCard_t card );
const QualityPick_t *QualityPicks( int &nCount );
// null for a setting it leaves alone
const QualityPick_t *QualityPickFor( const char *pSetting );

#endif
