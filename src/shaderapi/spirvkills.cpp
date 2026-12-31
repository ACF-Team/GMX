#include "spirvkills.h"

#include <optional>

namespace
{
// from the SPIR-V specification
enum
{
	OP_ENTRY_POINT = 15, OP_CONSTANT_TRUE = 41, OP_CONSTANT_FALSE = 42, OP_CONSTANT = 43, OP_SPEC_TRUE = 48, OP_SPEC_FALSE = 49, OP_SPEC_CONSTANT = 50,
	OP_SPEC_OP = 52, OP_FUNCTION = 54, OP_CALL = 57, OP_DECORATE = 71, OP_LOGICAL_EQUAL = 164, OP_LOGICAL_NOT_EQUAL = 165, OP_LOGICAL_OR = 166, OP_LOGICAL_AND = 167,
	OP_LOGICAL_NOT = 168, OP_SELECT = 169, OP_IEQUAL = 170, OP_INOT_EQUAL = 171, OP_SGREATER = 173, OP_SGREATER_EQUAL = 175, OP_SLESS = 177, OP_SLESS_EQUAL = 179,
	OP_LABEL = 248, OP_BRANCH = 249, OP_BRANCH_IF = 250, OP_SWITCH = 251, OP_KILL = 252, OP_UNREACHABLE = 255, OP_TERMINATE = 4416, OP_DEMOTE = 5380,
	DECORATION_SPEC_ID = 1, HEADER_WORDS = 5,
};

struct Block_t
{
	std::vector<uint32_t> next, calls;
	bool discards = false;
};
}

bool SpirvDiscards( const uint32_t *pCode, size_t nWords, const std::vector<std::pair<uint32_t, int32_t>> &constants )
{
	if ( nWords < HEADER_WORDS )
		return true;
	// all by id. A label's block is its number in blocks, from 1
	const uint32_t bound = pCode[3];
	std::vector<uint32_t> specIds( bound, ~0u ), starts( bound ), numbers( bound );
	std::vector<std::optional<int32_t>> values( bound );
	std::vector<Block_t> blocks( 1 );
	auto value = [&]( uint32_t id ) { return id < bound ? values[id] : std::nullopt; };
	uint32_t entry = 0, function = 0;
	Block_t *pBlock = nullptr;
	for ( size_t at = HEADER_WORDS; at < nWords; )
	{
		const uint32_t op = pCode[at] & 0xFFFF, count = pCode[at] >> 16;
		if ( !count || at + count > nWords )
			return true;
		const uint32_t *w = &pCode[at];
		at += count;
		switch ( op )
		{
		case OP_ENTRY_POINT:
			entry = w[2];
			break;
		case OP_DECORATE:
			if ( count > 3 && w[2] == DECORATION_SPEC_ID )
				specIds[w[1]] = w[3];
			break;
		case OP_CONSTANT_TRUE:
		case OP_CONSTANT_FALSE:
			values[w[2]] = op == OP_CONSTANT_TRUE;
			break;
		case OP_CONSTANT:
			if ( count == 4 )
				values[w[2]] = (int32_t)w[3];
			break;
		case OP_SPEC_TRUE:
		case OP_SPEC_FALSE:
		case OP_SPEC_CONSTANT:
			for ( const auto &[number, set] : constants )
			{
				if ( specIds[w[2]] == number )
					values[w[2]] = set;
			}
			break;
		case OP_SPEC_OP:
		{
			const auto a = count > 4 ? value( w[4] ) : std::nullopt, b = count > 5 ? value( w[5] ) : std::nullopt;
			std::optional<int32_t> made;
			switch ( w[3] )
			{
			case OP_LOGICAL_NOT: if ( a ) made = !*a; break;
			case OP_LOGICAL_OR: if ( ( a && *a ) || ( b && *b ) ) made = 1; else if ( a && b ) made = 0; break;
			case OP_LOGICAL_AND: if ( ( a && !*a ) || ( b && !*b ) ) made = 0; else if ( a && b ) made = 1; break;
			case OP_LOGICAL_EQUAL: case OP_IEQUAL: if ( a && b ) made = *a == *b; break;
			case OP_LOGICAL_NOT_EQUAL: case OP_INOT_EQUAL: if ( a && b ) made = *a != *b; break;
			case OP_SGREATER: if ( a && b ) made = *a > *b; break;
			case OP_SGREATER_EQUAL: if ( a && b ) made = *a >= *b; break;
			case OP_SLESS: if ( a && b ) made = *a < *b; break;
			case OP_SLESS_EQUAL: if ( a && b ) made = *a <= *b; break;
			case OP_SELECT: if ( a && count > 6 ) made = value( *a ? w[5] : w[6] ); break;
			}
			if ( made )
				values[w[2]] = *made;
			break;
		}
		case OP_FUNCTION:
			function = w[2];
			break;
		case OP_LABEL:
			numbers[w[1]] = (uint32_t)blocks.size();
			pBlock = &blocks.emplace_back();
			if ( !starts[function] )
				starts[function] = w[1];
			break;
		case OP_CALL:
			pBlock->calls.push_back( w[3] );
			break;
		case OP_BRANCH:
			pBlock->next = { w[1] };
			break;
		case OP_BRANCH_IF:
			if ( const auto way = value( w[1] ) )
				pBlock->next = { *way ? w[2] : w[3] };
			else
				pBlock->next = { w[2], w[3] };
			break;
		case OP_SWITCH:
			pBlock->next = { w[2] };
			for ( uint32_t i = 4; i < count; i += 2 )
				pBlock->next.push_back( w[i] );
			break;
		case OP_KILL:
		case OP_TERMINATE:
		case OP_DEMOTE:
			pBlock->discards = true;
			break;
		}
	}
	std::vector<bool> seen( blocks.size() );
	std::vector<uint32_t> left = { starts[entry] };
	while ( !left.empty() )
	{
		const uint32_t number = numbers[left.back()];
		left.pop_back();
		if ( seen[number] )
			continue;
		seen[number] = true;
		const Block_t &block = blocks[number];
		if ( block.discards )
			return true;
		left.insert( left.end(), block.next.begin(), block.next.end() );
		for ( const uint32_t called : block.calls )
			left.push_back( starts[called] );
	}
	return false;
}

std::vector<uint32_t> SpirvWithoutDiscards( const uint32_t *pCode, size_t nWords )
{
	std::vector<uint32_t> made;
	for ( size_t at = HEADER_WORDS; at < nWords; at += pCode[at] >> 16 )
	{
		const uint32_t op = pCode[at] & 0xFFFF;
		if ( !( pCode[at] >> 16 ) || op == OP_DEMOTE )
			return {};
		if ( op != OP_KILL && op != OP_TERMINATE )
			continue;
		if ( made.empty() )
			made.assign( pCode, pCode + nWords );
		made[at] = 1u << 16 | OP_UNREACHABLE;
	}
	return made;
}
