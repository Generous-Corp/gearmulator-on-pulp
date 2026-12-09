-- LUA-doc control: the external script with `document` shadowed by nil
local document = nil
extDocType = type(document)
document:SetAttribute("data-ext", "1")
