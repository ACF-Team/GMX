/* What LuaJIT doesn't tell: whether it's in a hook, or in a finalizer or an event of its own, which count as one. By its own header, so
   it's looked for where this build has it */
#include "lj_obj.h"

int GmxRecipeInHook( lua_State *L )
{
	return ( *(volatile uint8_t *)&G( L )->hookmask & HOOK_ACTIVE ) != 0;
}
