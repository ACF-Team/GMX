#include "shaderapi/watertext.h"

#include <gtest/gtest.h>

#include <random>
#include <string>

namespace
{
	std::string Checked(const std::string& text)
	{
		std::string checked, error;
		return CheckWaterLook(text, checked, error) ? checked : "wrong: " + error;
	}

	std::string Look(const std::string& body) { return "float4 Look( Water w ) { " + body + " return 1; }"; }

	bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
}

TEST(WaterText, LoopsCountWhatTheyDo)
{
	EXPECT_TRUE(Has(Checked(Look("for ( int i = 0; i < 8; i++ ) x += i;")), " ) && ( i < 8 ); i++ ) x += i;"));
	EXPECT_TRUE(Has(Checked(Look("for ( ;; ) x++;")), "for ( ;gmx_More( "));
	EXPECT_TRUE(Has(Checked(Look("while ( true );")), " ) && ( true "));
	EXPECT_TRUE(Has(Checked(Look("do { x++; } while ( x < 3 );")), "while ( gmx_More( "));
	EXPECT_TRUE(Has(Checked(Look("[loop] for ( int i = 0; i < min( a, b ); i++ ) { if ( i ) continue; else break; }")), "&& ( i < min( a, b ) )"));
}

TEST(WaterText, EveryLoopInOthersIsCounted)
{
	const auto text = Checked("float Slow( float x ) { do { while ( x ) for ( ;; ) x++; } while ( x ); return x; }" + Look("for ( ;; ) for ( ;; ) { Slow( 1 ); }"));
	std::size_t loops = 0;
	for (std::size_t at = 0; (at = text.find("gmx_More", at)) != std::string::npos; ++at)
		++loops;
	EXPECT_EQ(loops, 5u) << text;
}

TEST(WaterText, WhatALoopCallsCounts)
{
	EXPECT_TRUE(Has(Checked(Look("for ( ;; ) x += Usual( w ).r;")), "gmx_More( 20"));
	EXPECT_TRUE(Has(Checked("float F() { return tex2D( texture1, 0 ).r; }" + Look("while ( 1 ) F();")), "gmx_More( "));
}

TEST(WaterText, TheLineIsTheArtists)
{
	EXPECT_EQ(Checked("\n#line 1\n\n\nfloat4 Look( Water w ) { cbuffer x; }"), "wrong: line 3: cbuffer isn't for a look");
	EXPECT_EQ(Checked("float4 Look( Water w )\n{\n\tfor ( int i = 0; i < 3 ) x++;\n}"), "wrong: line 3: a for wants two ;");
}

TEST(WaterText, RefusesWhatItMayNot)
{
	EXPECT_EQ(Checked("float4 Look( Water w ) { gmx_left = 1000000; return 1; }"), "wrong: line 1: names from gmx_ on aren't for a look");
	EXPECT_EQ(Checked("Texture2D mine;" + Look("")), "wrong: line 1: a look's textures are basetexture and texture1 to texture3");
	EXPECT_EQ(Checked("RWTexture2D<float4> mine;" + Look("")), "wrong: line 1: RWTexture2D isn't for a look");
	EXPECT_EQ(Checked("float F( float x );\nfloat G( float x ) { return F( x ); }\nfloat F( float x ) { return G( x ); }" + Look("F( 1 );")), "wrong: line 3: F calls itself");
	EXPECT_EQ(Checked("float4 look( Water w ) { return 1; }"), "wrong: it has no float4 Look( Water w )");
	EXPECT_EQ(Checked(Look("{")), "wrong: line 1: a { with no }");
	EXPECT_FALSE(Has(Checked("float Of( Texture2D t ) { return tex2D( t, 0 ).r; }" + Look("Of( texture1 );")), "wrong"));
}

TEST(WaterText, FunctionsThatGrowAreRefused)
{
	std::string text = "float F0( float x ) { return x + 1; }";
	for (int i = 1; i < 40; ++i)
	{
		const auto last = "F" + std::to_string(i - 1);
		text += "float F" + std::to_string(i) + "( float x ) { return " + last + "( x ) + " + last + "( x ); }";
	}
	EXPECT_TRUE(Has(Checked(text + Look("F39( 1 );")), "is too long"));
}

TEST(WaterText, AnythingCanBeInIt)
{
	const char* const words[] = {"for", "while", "do", "if", "else", "(", ")", "{", "}", ";", "[", "]", "Look", "float4", "Water", "w", "x", "=", "1.5e-3", "+", "return", "F", "\n", "#line 7\n", "//a\n", "/*", "*/", ",", ".", "&&", ":", "switch", "\xc3\xa4"};
	std::mt19937 random(7);
	std::string checked, error;
	for (int n = 0; n < 20000; ++n)
	{
		std::string text;
		for (int i = static_cast<int>(random() % 60); i > 0; --i)
			text += std::string(words[random() % std::size(words)]) + (random() % 3 ? " " : "");
		CheckWaterLook(text, checked, error);
		CheckWaterLook("float4 Look( Water w ) {" + text + "}", checked, error);
	}
}

TEST(WaterText, ItsOwnNamesGetOutOfTheWay)
{
	const std::string water = "struct Water { float depth; };\nfloat3 Sky( float3 way );\n#ifdef ARTIST\n//ARTIST\n#endif\n"
							  "cbuffer View { float4 view_up; };\nstatic const float PI = 3.14, TWO = 2.0;\nTexture2D<float> depth;\n"
							  "float Grain( float2 pixel ) { return pixel.x * PI + view_up.x + TWO; }\nfloat3 Sky( float3 way ) { return Grain( way.xy ); }\n"
							  "float4 main() { Water w; w.depth = Grain( 0 ) + depth.Load( 0 ); return Look( w ); }\n";
	const auto whole = WaterLookSource(water, "static const float PI = 3;\nfloat Grain( float2 a ) { return PI; }");
	EXPECT_TRUE(Has(whole, "gmx_PI = 3.14, gmx_TWO = 2.0")) << whole;
	EXPECT_TRUE(Has(whole, "float gmx_Grain( float2 pixel ) { return pixel.x * gmx_PI + gmx_view_up.x + gmx_TWO; }"));
	EXPECT_TRUE(Has(whole, "float3 Sky( float3 way ) { return gmx_Grain( way.xy ); }"));
	EXPECT_TRUE(Has(whole, "w.depth = gmx_Grain( 0 ) + gmx_depth.Load( 0 ); return Look( w );"));
	EXPECT_TRUE(Has(whole, "\nfloat Grain( float2 a ) { return PI; }"));
}
