-- LUA-dom: each DOM accessor of the spec, read and written from Lua. The test compares
-- every reading with the element's C++ value, and each write with what C++ then reads.
function domProbe(doc)
	local box = doc:GetElementById("box")
	dom = {}
	dom.id = box.id
	dom.offset_width = box.offset_width
	dom.offset_height = box.offset_height
	dom.attr = box:GetAttribute("data-x")
	dom.style_width = box.style.width
	dom.inner_rml = box.inner_rml
	dom.parent_id = box.parent_node.id
	dom.first_child_id = box.first_child.id
	dom.owner_id = box.owner_document.id

	box:SetAttribute("data-y", "9")
	box:SetClass("on", true)
	box.style["margin-left"] = "3px"
	doc:GetElementById("writes").inner_rml = '<div id="w1"/><div id="w2"/>'
end
