-- Drawn by the Lua canvas in both builds. canvas_el.rml paints it in a <canvas>
-- element for pulpRmlComponentTest's EL-canvas check; canvas_el_reference.rgba is
-- the JUCE build's render of it (canvasJuceReference's juce.rgba, 200x120,
-- premultiplied RGBA). canvasOffset moves every shape right by that many pixels
-- (the control).

function canvasPaint(ctx)
	local o = canvasOffset or 0

	ctx.fillStyle = "#202830"
	ctx:fillRect(0, 0, 200, 120)

	-- linear gradient, red to blue
	local lin = ctx:createLinearGradient(10 + o, 0, 90 + o, 0)
	lin:addColorStop(0, "#ff0000")
	lin:addColorStop(1, "rgb(0, 0, 255)")
	ctx.fillStyle = lin
	ctx:fillRect(10 + o, 10, 80, 40)

	-- radial gradient in a circle, white to transparent green
	local rad = ctx:createRadialGradient(150 + o, 30, 0, 150 + o, 30, 25)
	rad:addColorStop(0, "#ffffff")
	rad:addColorStop(1, "#00ff0000")
	ctx.fillStyle = rad
	ctx:beginPath()
	ctx:arc(150 + o, 30, 25, 0, math.pi * 2)
	ctx:fill()

	-- a filled path
	ctx.fillStyle = "#ffcc00"
	ctx:beginPath()
	ctx:moveTo(20 + o, 110)
	ctx:lineTo(60 + o, 65)
	ctx:lineTo(100 + o, 110)
	ctx:closePath()
	ctx:fill()

	-- a stroked path
	ctx.strokeStyle = "#00ffff"
	ctx.lineWidth = 4
	ctx.lineJoin = "round"
	ctx.lineCap = "round"
	ctx:beginPath()
	ctx:moveTo(115 + o, 110)
	ctx:lineTo(140 + o, 70)
	ctx:lineTo(165 + o, 105)
	ctx:lineTo(190 + o, 70)
	ctx:stroke()
end

function attachCanvas(document)
	local element = document:GetElementById("canvas")
	Element.As.Canvas(element):setPaintFunction(canvasPaint)
end
