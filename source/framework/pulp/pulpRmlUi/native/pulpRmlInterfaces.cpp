#include "pulpRmlInterfaces.h"

#include "pulpLuaHardening.h"

namespace juceRmlUi
{
	void RmlInterfacesDeleter::operator()(RmlInterfaces* _interfaces) const
	{
		if (!_interfaces)
			return;
		pulpRmlUi::beginLuaShutdown(_interfaces->getCoreInstance().lua_state);
		delete _interfaces;
	}

	RmlInterfacesPtr createRmlInterfaces(DataProvider& _dataProvider)
	{
		RmlInterfacesPtr interfaces(new RmlInterfaces(_dataProvider));
		pulpRmlUi::hardenLuaState(interfaces->getCoreInstance().lua_state);
		return interfaces;
	}
}
