-- LUA-sandbox: which libraries a skin script sees. The test runs this file as a skin
-- script and, as the control, in a state with every standard library open.
sandbox = {}
for _, name in ipairs({ "io", "os", "package", "debug", "require", "dofile", "loadfile", "load",
		"string", "table", "math", "coroutine", "utf8", "collectgarbage" }) do
	sandbox[name] = type(_G[name])
end
sandbox.requireOk = pcall(function() return require("os") end)
if loadfile then
	local chunk, err = loadfile("/etc/hosts")
	sandbox.loadfileReads = chunk and "compiled" or tostring(err)
end
