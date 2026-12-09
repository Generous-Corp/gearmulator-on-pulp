-- LUA-error: a runtime error two calls deep, so the traceback has frames to name
local function inner()
	local t = nil
	return t.field
end

function explode()
	inner()
end
