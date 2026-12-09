#pragma once

// The Pulp lane's implementation of juceRmlUi/rmlInterfacesFactory.h (createRmlInterfaces and its
// deleter), the one way the editor and the tests create the RmlUi interfaces. The Lua state is
// hardened right after creation (lead rulings B5 and B6: no filesystem functions in Lua, bounded
// __gc) and its shutdown budget starts before the interfaces, and with them Rml::Shutdown and
// lua_close, are destroyed. rmlInterfaces.cpp is upstream code compiled unchanged, which is why the
// hook lives in the factory.

#include "juceRmlUi/rmlInterfaces.h"
#include "juceRmlUi/rmlInterfacesFactory.h"
