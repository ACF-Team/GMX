// An artist's own look for water as text, before it's compiled with water.hlsl on a player's machine (vkwatershader.cpp).
// A shader can hang the graphics card, and with it the computer, by going around a loop for ever. So each loop is made to count
// what it does, and all of them end once a pixel has done WATER_WORK of it

#pragma once

#include <string>

// How much a pixel can do: a word of the text is 1, a texture read 16, what water.hlsl does for a look more. A usual look is
// around 2000
static const int WATER_WORK = 65536;

// text without anything left for a preprocessor but #line. False with what's wrong, "line 12: ..."
bool CheckWaterLook( const std::string &text, std::string &checked, std::string &error );
// All of it to compile: water.hlsl's text with checked where it says, its own names out of the way of that's
std::string WaterLookSource( const std::string &water, const std::string &checked );
// Lines from here on are water.hlsl's own
static const int WATER_OWN_LINES = 100000;
