-- Loaded by luaApiTest as a user skin's script: the test adds a <script src> for this file to an
-- exported copy of Nodal's skin. Everything here records what the skin API answers; the test reads
-- the records and compares them with the processor's own values.

probeLoaded = true
probeDocType = type(document)

paramCalls = {}
partCalls = {}
varCalls = {}

function onParam(value, text)
	paramCalls[#paramCalls + 1] = { value = value, valueType = math.type(value), text = text, textType = type(text) }
end

function onPart(part)
	partCalls[#partCalls + 1] = part
end

function onVar(value, scope)
	varCalls[#varCalls + 1] = { value = value, valueType = type(value), scope = scope }
end

noteOns = {}
noteOffs = {}

function onNoteOn(note, velocity, channel)
	noteOns[#noteOns + 1] = note .. "/" .. velocity .. "/" .. channel
end

function onNoteOff(note, channel)
	noteOffs[#noteOffs + 1] = note .. "/" .. channel
end
