#pragma once

#include <memory>

namespace juceRmlUi
{
	class DataProvider;
	class RmlInterfaces;

	// How an editor gets its RmlUi interfaces. Each frontend implements this once
	// (rmlInterfacesFactoryJuce.cpp for JUCE), so a frontend can prepare the interfaces before
	// use and shut them down in its own order.
	struct RmlInterfacesDeleter
	{
		void operator()(RmlInterfaces* _interfaces) const;
	};

	using RmlInterfacesPtr = std::unique_ptr<RmlInterfaces, RmlInterfacesDeleter>;

	RmlInterfacesPtr createRmlInterfaces(DataProvider& _dataProvider);
}
