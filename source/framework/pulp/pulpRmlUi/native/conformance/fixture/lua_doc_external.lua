-- LUA-doc: an external script sees the document it was loaded for
extDocType = type(document)
document:SetAttribute("data-ext", "1")
