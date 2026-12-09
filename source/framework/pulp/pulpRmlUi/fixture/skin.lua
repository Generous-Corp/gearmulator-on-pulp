PulpBootstrap = PulpBootstrap or {count = 0}

function PulpBootstrap.Mark(document)
  PulpBootstrap.count = PulpBootstrap.count + 1
  Log.Message(Log.logtype.info, "fixture skin loaded")
  document:SetAttribute("data-pulp", "loaded")
  document:SetAttribute("data-count", tostring(PulpBootstrap.count))
  local safe = os == nil and io == nil and package == nil and debug == nil
  safe = safe and type(coroutine) == "table" and type(table) == "table"
  safe = safe and type(string) == "table" and type(math) == "table" and type(utf8) == "table"
  document:SetAttribute("data-lua-sandbox", safe and "safe" or "unsafe")
  document:SetAttribute("data-lua-log", "sent")
  document:SetAttribute("data-lua-rmlui", type(rmlui))
  document:SetAttribute("data-lua-rmlui-key", type(rmlui.key_identifier.A))
  if params ~= nil and skinvars ~= nil then
    document:SetAttribute("data-lua-params", tostring(params.get("Cutoff")))
    document:SetAttribute("data-lua-param-text", params.getText("Cutoff"))
    local info = params.getInfo("Cutoff")
    document:SetAttribute("data-lua-param-range", tostring(info.min) .. ":" .. tostring(info.max))
    document:SetAttribute("data-lua-current-part", tostring(params.getCurrentPart()))
    skinvars.set("accent", "teal")
    document:SetAttribute("data-lua-skinvar", tostring(skinvars.get("accent")))
    skinvars.set("theme", "dark", "global")
    document:SetAttribute("data-lua-global-skinvar", tostring(skinvars.get("theme")))
  end
  if midi ~= nil then
    midi.onNoteOn(function(note, velocity, channel)
      document:SetAttribute("data-midi-note", tostring(note) .. ":" .. tostring(velocity) .. ":" .. tostring(channel))
    end)
    midi.onNoteOff(function(note, channel)
      document:SetAttribute("data-midi-off", tostring(note) .. ":" .. tostring(channel))
    end)
  end
end

function PulpBootstrap.Click(event, document)
  if params ~= nil then
    params.set("Cutoff", 0.5)
    document:SetAttribute("data-lua-params", tostring(params.get("Cutoff")))
  end
  document:SetAttribute("data-lua-click", "handled")
end
