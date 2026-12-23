#include "recipe_input.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// Scripts put together from the bytes: lists of every kind and all the steps, with wrong things and numbers nobody
// expects now and then. A script never gets a place in memory or a library, and does the same without LuaJIT's compiler

namespace recipe = gmx::recipe;

namespace
{
	/// Try calls and carries on after an error, Look takes in what a script was handed. "said" is the sums' and escapes'
	/// address
	const char* const Extend = R"lua(
local env, Handle, Shape = ...
local ffi = require("ffi")
require("jit.opt").start("hotloop=2", "hotexit=1")
local out = ffi.cast("double *", SAID)
local pcall, type, tostring, tonumber, find, rawget = pcall, type, tostring, tonumber, string.find, rawget
local fine = { number = true, string = true, ["nil"] = true, boolean = true }
local function mix(x)
	if x ~= x then x = 12345 elseif x == math.huge then x = 54321 elseif x == -math.huge then x = 23456 end
	out[0] = (out[0] * 31 + (x % 1048573) * 1024) % 9007199254740881
end
env.Try = function(f)
	local ok, why = pcall(f)
	mix(ok and 1 or 2)
	if not ok and type(why) == "string" and find(why, "took too long", 1, true) then error(why, 0) end
end
env.Look = function(v)
	local t = type(v)
	if t == "cdata" then
		local name = tostring(ffi.typeof(v))
		if find(name, "[%*%[]") or find(name, "void", 1, true) then out[1] = 1 end
		-- a number of ffi's own cast to a pointer is one
		if find(name, "struct", 1, true) then
			local at = ffi.cast("const double *", ffi.cast("const void *", v))
			for i = 0, ffi.sizeof(v) / 8 - 1 do mix(at[i]) end
		else mix(tonumber(v)) end
	elseif t == "table" then
		if v[Handle] then mix(v[Handle].count) elseif v[Shape] then mix(v[Shape]) elseif rawget(v, "loadstring") or rawget(v, "cast") then out[1] = 2 end
	elseif t == "number" then mix(v)
	elseif not fine[t] then out[1] = 3 end
	return v
end
)lua";

	const char* const Kinds[] = {"node road d x y z", "group road from to low high", "group ring x y", "group ax ay bx by", "group ax ay bx by line",
		"group road from to", "group ax ay az bx by bz half", "x y", "a b", "road section closed plain x0 y0 x1 y1 u0 u1", "group from to low high",
		"road d x y z wx wy", "road x y d across z", "group x y z u v", "a b c surface", "group x y", "road material top raised", "road from to",
		"road from to side", "road last tx ty tz ux uy uz mx my", "radius", "a", "a b c d e f g h", "x yy", "group road from to low high more"};
	constexpr int KindCount = static_cast<int>(std::size(Kinds)), Lists = 8;
	const char* const Names[Lists] = {"a", "b", "c", "d", "e", "f", "g", "h"};

	std::string Text(double value)
	{
		if (value != value)
			return "(0/0)";
		if (std::isinf(value))
			return value > 0.0 ? "(1/0)" : "(-1/0)";
		char text[40];
		std::snprintf(text, sizeof(text), "(%.17g)", value);
		return text;
	}

	std::string FirstField(const char* fields)
	{
		const char* end = std::strchr(fields, ' ');
		return end ? std::string(fields, end) : fields;
	}

	class Writer
	{
	public:
		explicit Writer(Choices& choices) : c(choices)
		{
			for (int& kind : kinds)
				kind = c.Below(KindCount);
		}

		std::string Whole()
		{
			std::string s = "local a, b, c, d, e, f, g, h, S, Q\nlocal n = 0\nfunction Make()\n";
			for (int i = 0; i < Lists; ++i)
			{
				s += "Try(function() " + std::string(Names[i]) + " = List '" + Kinds[kinds[i]] + "'";
				if (!c.OneIn(5))
					s += " for i = 1, " + std::to_string(c.OneIn(12) ? 5000 : 1 + c.Below(60)) + " do " + Fill(i) + " end";
				s += " end)\n";
			}
			s += "Try(function() local w = List 'group ring x y' for i = 1, " + std::to_string(3 + c.Below(40)) + " do w:add(1 + i % 3, " + (c.OneIn(2) ? "1" : "i % 5") +
				", i * " + std::to_string(c.Below(977)) + " % 2000, i * i * " + std::to_string(c.Below(577)) + " % 1900) end S = steps.rings(w) end)\n";
			s += "Try(function() local w = List 'group road from to low high' for i = 1, 6 do w:add(1 + i % 3, 1 + i % 2, " + Text(c.Between(0, 500)) + ", " + Text(c.Between(500, 4000)) +
				", " + Text(c.Between(-400, 0)) + ", " + Text(c.Between(0, 400)) + ") end Q = steps.strips(w, " + (c.OneIn(2) ? "true" : "false") + ") end)\n";
			for (int i = 0; i < 40 && !c.Done(); ++i)
			{
				// hot now and then, for the compiler
				s += "Try(function() for i = 1, " + std::string(c.OneIn(3) ? "40" : "1") + " do " + One() + " end end)\n";
			}
			// all the way to a surface
			s += "Try(function() local p, t, o, l, q = List 'group x y z u v', List 'a b c surface', List 'road material top raised', List 'group ax ay az bx by bz half', List 'group x y' "
				"for i = 1, 4 do l:add(1 + i % 2, i * 100, 0, i * 9, i * 300, 900, i, 200) q:add(1, i * 333 % 1500, i * 777 % 1500) end Look(steps.triangles(" + ShapeOf() + ", " + Number(3, "256") +
				", p, t" + (c.OneIn(2) ? ", l, q" : "") + ")) o:add(1, " + Number(4, "1") + ", " + (c.OneIn(2) ? "1" : "0") + ", " + Number(6, "8") + ") for i = 1, t:count() do t:get(i).surface = " +
				Number(9, "1") + " end " + (c.OneIn(5) ? "Try(function() p:get(1).z = " + Text(c.Wild()) + " end) " : "") + "Look(steps.surfaces(p, t, o)) end)\n";
			return s + "end\n";
		}

	private:
		/// Now and then a wild number for the usual one
		std::string Number(int in, const char* usual) { return c.OneIn(in) ? Number() : usual; }

		std::string Number()
		{
			switch (c.Below(24))
			{
			case 1: case 2: case 3: return "n";
			case 4: return "i";
			case 5: return "'5'";
			case 6: return "1LL";
			case 7: return "0xffffffffffffffffULL";
			case 8: return "1i";
			default: return Text(c.Wild());
			}
		}

		std::string ListName() { return Names[c.Below(Lists)]; }

		std::string Any()
		{
			static const char* const things[] = {"nil", "{}", "'x y'", "S", "Q", "steps", "roads", "math", "function() end"};
			const int which = c.Below(12);
			return which < static_cast<int>(std::size(things)) ? things[which] : which == 9 ? Number() : ListName();
		}

		/// A list with those fields first, if there is one
		std::string Of(const char* fields)
		{
			if (c.OneIn(7))
				return Any();
			for (int k = 0, first = c.Below(Lists); k < Lists; ++k)
			{
				const int i = (first + k) % Lists;
				if (std::strncmp(Kinds[kinds[i]], fields, std::strlen(fields)) == 0)
					return Names[i];
			}
			return c.OneIn(4) ? ListName() : "List '" + std::string(fields) + (std::strcmp(fields, "group ax ay az") == 0 ? " bx by bz half'" : "'");
		}

		std::string ShapeOf() { return c.OneIn(12) ? Any() : c.OneIn(2) ? "S" : "Q"; }

		std::string Fill(int which)
		{
			const std::string fields = Kinds[kinds[which]];
			std::string s = std::string(Names[which]) + ":add(";
			int count = 1;
			for (const char letter : fields)
				count += letter == ' ';
			if (c.OneIn(20))
				count += c.Below(3) - 1;
			for (int j = 0; j < count; ++j)
			{
				const bool road = (j == 0 && fields.rfind("road", 0) == 0) || (j == 1 && fields.find(" road") == 5), group = j == 0 && fields.rfind("group", 0) == 0;
				s += j ? ", " : "";
				if (c.OneIn(5))
					s += Number();
				else if (road || group)
					s += c.OneIn(2) ? "1 + i % 3" : "1";
				else if (c.OneIn(3))
					s += "i * " + std::to_string(1 + c.Below(400)) + " % " + std::to_string(700 + c.Below(3000));
				else
					s += Text(c.Between(-2500.0, 2500.0));
			}
			return s + ")";
		}

		std::string One()
		{
			const int which = c.Below(Lists);
			const std::string list = Names[which], field = FirstField(Kinds[c.OneIn(3) ? c.Below(KindCount) : kinds[which]]);
			const std::string into = c.OneIn(2) ? "S = Look(" : "Q = Look(";
			switch (c.Below(36))
			{
			case 0: return Fill(which);
			case 1: return "Look(" + list + ":get(" + Number() + "))";
			case 2: return list + ":get(" + Number() + ")." + field + " = " + Any();
			case 3: return "n = Look(" + list + ":get(" + Number() + ")." + field + ")";
			case 4:
			{
				static const char* const methods[] = {"get", "add", "count", "sort", "clear"};
				return ListName() + "." + methods[c.Below(5)] + "(" + Any() + ", " + Number() + ", " + Number() + ", " + Number() + ", " + Number() + ")";
			}
			case 5: return list + ":clear()";
			case 6: return list + ":sort('" + field + "'" + (c.OneIn(2) ? ", '" + field + "'" : "") + ")";
			case 7:
			{
				static const char* const signs[] = {"+", "-", "*", "..", "<", "=="};
				return "Look(" + Any() + " " + signs[c.Below(6)] + " " + Any() + ")";
			}
			case 8: return "local q = Look(" + list + ":get(1)) Look(q[" + Number() + "])";
			case 9: return "local q = Look(" + list + ":get(1)) for i = 1, 300 do " + Fill(which) + " end Look(q)";
			case 10: return "Look(steps.row(" + Number() + ", " + Number() + "))";
			case 11: return "steps.meets(" + Of("node road d x y z") + ", " + Number() + ")";
			case 12: return into + "steps.strips(" + Of("group road from to low high") + ", " + (c.OneIn(2) ? "true" : "false") + "))";
			case 13: return into + "steps.rings(" + Of("group ring x y") + "))";
			case 14: return into + "steps.join(" + ShapeOf() + ", " + ShapeOf() + "))";
			case 15: return into + "steps.cut(" + ShapeOf() + ", " + ShapeOf() + "))";
			case 16: return into + "steps.common(" + ShapeOf() + ", " + ShapeOf() + "))";
			case 17: return into + "steps.round(" + ShapeOf() + ", " + (c.OneIn(3) ? Of("radius") : Number()) + "))";
			case 18: return into + "steps.simple(" + ShapeOf() + ", " + Number() + "))";
			case 19: return "Look(steps.corners(" + ShapeOf() + ", " + Of("group ring x y") + "))";
			case 20: return "Look(steps.edges(" + ShapeOf() + ", " + Number() + ", " + Of("group ax ay bx by") + (c.OneIn(2) ? ", " + Of("group ax ay az") : "") + "))";
			case 21: return "Look(steps." + std::string(c.OneIn(2) ? "outside" : "inside") + "(" + Of("group ax ay bx by") + ", " + ShapeOf() + ", " + Number() + ", " + Of("group ax ay bx by") + "))";
			case 22: return "Look(steps.near(" + ShapeOf() + ", " + Number() + ", " + Of("group road from to") + "))";
			case 23: return "Look(steps.middles(" + Of("group road from to low high") + ", " + Of("group ax ay az") + "))";
			case 24: return "Look(steps.pairs(" + Of("x y") + ", " + Number() + ", " + Of("a b") + "))";
			case 25: return "Look(steps.profile(" + Of("road section closed plain x0 y0 x1 y1 u0 u1") + "))";
			case 26: return "Look(steps.lengths(" + ShapeOf() + ", " + Of("group road from to") + ", " + Of("group from to low high") + "))";
			case 27: return "Look(steps.rows(" + Of("road d x y z wx wy") + "))";
			case 28: return "Look(steps.along(" + Of("road x y d across z") + "))";
			case 29: return "Look(steps.heights(" + Of("group x y z u v") + ", " + Of("group ax ay az") + "))";
			case 30: case 31:
				return "Look(steps.triangles(" + ShapeOf() + ", " + Number() + ", " + Of("group x y z u v") + ", " + Of("a b c surface") +
					(c.OneIn(2) ? ", " + Of("group ax ay az") + (c.OneIn(2) ? ", " + Of("group x y") : "") : "") + "))";
			case 32: return "Look(steps.surfaces(" + Of("group x y z u v") + ", " + Of("a b c surface") + ", " + Of("road material top raised") + "))";
			case 33: return c.OneIn(2) ? "Look(steps.cuts(" + Of("road from to") + "))" : "Look(steps.gaps(" + Of("road from to side") + "))";
			case 34: return "Look(steps.ends(" + Of("road last tx ty tz ux uy uz mx my") + "))";
			default:
			{
				static const char* const functions[] = {"sincos", "atan2", "floor", "max"};
				return "Look(math." + std::string(functions[c.Below(4)]) + "(" + Number() + ", " + Number() + "))";
			}
			}
		}

		Choices& c;
		int kinds[Lists];
	};
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	Choices choices(data, size);
	TestRoads roads;
	AddRoads(choices, roads, choices.OneIn(4));
	const std::string script = Writer(choices).Whole();
	if (std::getenv("GMX_FUZZ_SHOW"))
		std::fprintf(stderr, "%s\n", script.c_str());

	double said[2][2] = {}, made[2] = {};
	bool late = false;
	for (int i = 0; i < 2; ++i)
	{
		recipe::Limits limits;
		limits.seconds = 3.0;
		limits.stepBytes = std::int64_t{256} << 20;
		limits.luaBytes = std::size_t{64} << 20;
		limits.compile = i == 0;
		limits.extend = Extend;
		char address[32];
		std::snprintf(address, sizeof(address), "0x%" PRIxPTR "ULL", reinterpret_cast<std::uintptr_t>(said[i]));
		limits.extend.replace(limits.extend.find("SAID"), 4, address);
		std::vector<curvegeometry::CurveJoins> joins;
		std::string error;
		if (recipe::Decide(roads.curves, {{"script", script}}, {"Make"}, limits, joins, error))
			made[i] = SumOf(joins);
		else if (error.find("too long") != std::string::npos || error.find("memory") != std::string::npos)
			late = true;
		else
		{
			std::fprintf(stderr, "ended: %s\n", error.c_str());
			std::abort();
		}
		if (said[i][1] != 0.0)
		{
			std::fprintf(stderr, "a script got out: %g\n", said[i][1]);
			std::abort();
		}
	}
	if (!late && (said[0][0] != said[1][0] || made[0] != made[1]))
	{
		std::fprintf(stderr, "compiled and not compiled differ: %.17g %.17g, %.17g %.17g\n", said[0][0], said[1][0], made[0], made[1]);
		std::abort();
	}
	return 0;
}
