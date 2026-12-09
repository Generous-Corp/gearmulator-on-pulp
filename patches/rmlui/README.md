# RmlUi backports

Fixes from upstream RmlUi (https://github.com/mikke89/RmlUi) that the fork applies to the
`source/3rdparty/RmlUi` submodule at configure time, in both lanes, until gearmulator's RmlUi pin
(dsp56300/RmlUi 0c8e94e4, from 2.2.27) includes them. `source/framework/pulp/cmake/PulpRmlUiBackports.cmake`
applies each patch here with patch(1) when it is not applied yet and reports what it did.

| Patch | Upstream | Why | Dropped when |
|---|---|---|---|
| 0001 | RmlUi 3707ab5382262208e5b215c9f7c1f9e25c20fab6, "Avoid out-of-bounds in widget text input before formatting", issue #958 | A mouse-down on a text field whose lines were not formatted yet crashes in `WidgetTextInput::CalculateCharacterIndex` (backlog B2); reached on m5s even after the document had rendered once. The patch file is upstream's, unchanged. | gearmulator's RmlUi pin includes 3707ab53. The request to bump dsp56300/RmlUi stays open, to be filed by a human |
| 0002 | not upstream yet (a patch for RmlUi, MIT) | `Context::SetContentChangedCallback` and `NotifyContentChanged`, called when a layout, style property, definition (class, pseudo-class, id) or data model variable is dirtied outside `Update()`. The Pulp editor uses it to request an update at once for a change nobody asked an update for (a script, a device callback), instead of waiting for its idle update. | RmlUi has an equivalent, or the idle update is no longer a quarter of a second |

The original framework plug-in (the A/B "original") has its own RmlUi without this fix and may still
crash this way; that is a defect of the original, not a parity row.

The patches carry RmlUi's license:

```
MIT License

Copyright (c) 2008-2014 CodePoint Ltd, Shift Technology Ltd, and contributors
Copyright (c) 2019-2025 The RmlUi Team, and contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
