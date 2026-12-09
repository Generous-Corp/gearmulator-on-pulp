#!/usr/bin/env python3
"""SK-1: asset closure of every registered built-in skin.

A skin ships as binary data: the files addSkin() globs from the skin folder
(png, rml, rcss, ttf, lua, svg) plus the root, the product's ASSETS, and the
shared jucePluginData files. The data provider resolves a name by its file name
alone, so a reference resolves when a file of that name is in the bundle.

The closure starts at the root document plus the templates the editor injects
(tus_patchmanager.rml, tus_colorpicker.rml, tus_settings.rml, and the product's
own tus_settings_*<product>*.rml) and follows, recursively:
  - <link href>, <script src>, <img src>, any other src= attribute;
  - in RCSS and inline style: url(...), @spritesheet src, and image(...) names.
An image(...) name with an extension is a file; without one it must be a sprite
that some loaded @spritesheet defines. Every .ttf in the bundle is loaded by the
component regardless of references, so fonts count as reached.

Output: one skin-closure-<product>-<skin>.json per skin, with the sha256 of
every reached file, the unresolved references (file and sprite), and the
bundled files nothing reaches. Exit 1 when a skin has an unresolved reference
that is not listed in --known.

This is a static check. It does not load the skin; a real skin needs the
plugin layer, which the Pulp lane does not have yet.
"""

import argparse
import hashlib
import html.parser
import json
import os
import re
import sys

SKIN_EXTS = (".png", ".rml", ".rcss", ".ttf", ".lua", ".svg")
DEFAULT_TEMPLATES = ("tus_patchmanager.rml", "tus_colorpicker.rml", "tus_settings.rml")

ADD_SKIN = re.compile(r'addSkin\(\s*"([^"]+)"\s+"([^"]+)"\s+"([^"]+)"\s+"([^"]+)"\s*\)')
SET_ASSETS = re.compile(r'SET\(\s*ASSETS\b(.*?)\)', re.S | re.I)
QUOTED = re.compile(r'"([^"]+)"')

XML_COMMENT = re.compile(r'<!--.*?-->', re.S)
CSS_COMMENT = re.compile(r'/\*.*?\*/', re.S)
class StartTags(html.parser.HTMLParser):
	"""(tag, attributes) of every start tag. A lenient HTML tokenizer: attribute
	values may hold '<' and '>' (data-class conditions do), and a skin may carry
	a stray quote (jeTrancy.rml: debugger=1"), which an unquoted value absorbs."""

	def __init__(self, text):
		super().__init__(convert_charrefs=True)
		self.tags = []
		self.feed(text)
		self.close()

	def handle_starttag(self, tag, attrs):
		self.tags.append((tag, {k: (v or "") for k, v in attrs}))

	handle_startendtag = handle_starttag
STYLE_BLOCK = re.compile(r'<style[^>]*>(.*?)</style>', re.S)
URL_REF = re.compile(r'url\(\s*["\']?([^"\')]+)["\']?\s*\)')
SPRITESHEET = re.compile(r'@spritesheet\s+([\w-]+)\s*\{(.*?)\}', re.S)
SPRITE_SRC = re.compile(r'\bsrc\s*:\s*([^;]+);')
SPRITE_NAME = re.compile(r'([\w-]+)\s*:\s*-?\d')
IMAGE_DECORATOR = re.compile(r'\bimage\(\s*([^\s)]+)')


def sha256(path):
	h = hashlib.sha256()
	with open(path, "rb") as f:
		for chunk in iter(lambda: f.read(1 << 16), b""):
			h.update(chunk)
	return h.hexdigest()


def read_text(path):
	with open(path, "r", encoding="utf-8", errors="replace") as f:
		return f.read()


def plugin_data_files(pd_dir):
	"""The files jucePluginData bundles: DATASOURCES and RMLSOURCES in its CMakeLists."""
	text = read_text(os.path.join(pd_dir, "CMakeLists.txt"))
	files = {}
	for block in re.findall(r'set\(\s*(?:DATASOURCES|RMLSOURCES)\b(.*?)\)', text, re.S):
		for token in block.split():
			name = os.path.basename(token.replace("${CMAKE_CURRENT_SOURCE_DIR}/", ""))
			if "." in name:
				files[name] = os.path.join(pd_dir, name)
	return files


def registered_skins(source_root, skip=("3rdparty", ".git")):
	"""(product, skin, folder, root, plugin dir, ASSETS) for every addSkin() call."""
	skins = []
	for dirpath, dirnames, filenames in os.walk(source_root):
		dirnames[:] = [d for d in dirnames if d not in skip]
		if "CMakeLists.txt" not in filenames:
			continue
		text = read_text(os.path.join(dirpath, "CMakeLists.txt"))
		matches = ADD_SKIN.findall(text)
		if not matches:
			continue
		assets = []
		m = SET_ASSETS.search(text)
		if m:
			assets = QUOTED.findall(m.group(1))
		for product, skin, folder, root in matches:
			skins.append((product, skin, folder, root, dirpath, assets))
	return sorted(skins)


def skin_bundle(plugin_dir, folder, root, assets, pd_files):
	"""Name -> path for every file the product's binary data and jucePluginData hold."""
	bundle = dict(pd_files)
	for name in assets:
		path = os.path.join(plugin_dir, name)
		if os.path.isfile(path):
			bundle[os.path.basename(name)] = path
	skin_dir = os.path.join(plugin_dir, folder)
	for name in sorted(os.listdir(skin_dir)):
		if name.lower().endswith(SKIN_EXTS):
			bundle[name] = os.path.join(skin_dir, name)
	bundle[root] = os.path.join(skin_dir, root)
	return bundle


def css_refs(css, sprites, sprite_refs):
	"""File references in RCSS text; sprite definitions and image() names are collected."""
	files = []
	for name, body in SPRITESHEET.findall(css):
		src = SPRITE_SRC.search(body)
		if src:
			files.append(src.group(1).strip())
		for sprite in SPRITE_NAME.findall(SPRITE_SRC.sub("", body)):
			sprites.add(sprite)
	files.extend(u.strip() for u in URL_REF.findall(css))
	for name in IMAGE_DECORATOR.findall(css):
		name = name.strip("\"'")
		if os.path.splitext(name)[1]:
			files.append(name)
		else:
			sprite_refs.add(name)
	return files


def closure(entry_names, bundle):
	reached = {}
	missing = {}
	sprites = set()
	sprite_refs = {}
	templates = set()
	template_refs = {}
	queue = list(entry_names)
	while queue:
		name, referrer = queue.pop(0)
		base = os.path.basename(name)
		if base in reached:
			continue
		if base not in bundle:
			missing.setdefault(base, set()).add(referrer)
			continue
		reached[base] = bundle[base]
		if not base.endswith((".rml", ".rcss")):
			continue
		text = read_text(bundle[base])
		local_sprite_refs = set()
		if base.endswith(".rml"):
			text = XML_COMMENT.sub("", text)
			refs = []
			inline_css = STYLE_BLOCK.findall(text)
			for tag, attrs in StartTags(text).tags:
				if "style" in attrs:
					inline_css.append(attrs["style"])
				if tag == "template" and "name" in attrs:
					templates.add(attrs["name"])
				for key in ("src", "href"):
					if key not in attrs:
						continue
					# <template src="x"> names a template, not a file
					if tag == "template":
						template_refs.setdefault(attrs[key], set()).add(base)
					else:
						refs.append(attrs[key])
			for css in inline_css:
				refs.extend(css_refs(CSS_COMMENT.sub("", css), sprites, local_sprite_refs))
		else:
			refs = css_refs(CSS_COMMENT.sub("", text), sprites, local_sprite_refs)
		for sprite in local_sprite_refs:
			sprite_refs.setdefault(sprite, set()).add(base)
		for ref in refs:
			ref = ref.strip()
			if not ref or ref.startswith(("#", "data:", "http:", "https:")):
				continue
			queue.append((ref, base))
	missing_sprites = {s: sorted(r) for s, r in sprite_refs.items() if s not in sprites}
	for name, referrers in template_refs.items():
		if name not in templates:
			missing_sprites["template:" + name] = sorted(referrers)
	return reached, {k: sorted(v) for k, v in missing.items()}, missing_sprites


def check_skin(product, skin, folder, root, plugin_dir, assets, pd_files, out_dir, known):
	bundle = skin_bundle(plugin_dir, folder, root, assets, pd_files)
	entries = [(root, "<root>")] + [(t, "<injected template>") for t in DEFAULT_TEMPLATES]
	for name in sorted(bundle):
		if name.startswith("tus_settings_") and name.endswith(".rml") and product in name:
			entries.append((name, "<injected product template>"))
	reached, missing, missing_sprites = closure(entries, bundle)
	for name in bundle:
		if name.endswith(".ttf"):
			reached.setdefault(name, bundle[name])

	unknown = sorted(n for n in missing if n not in known)
	record = {
		"product": product,
		"skin": skin,
		"root": root,
		"skin_folder": os.path.relpath(os.path.join(plugin_dir, folder), args.source_root),
		"bundle_files": len(bundle),
		"reached": {n: {"path": os.path.relpath(p, args.source_root), "sha256": sha256(p)} for n, p in sorted(reached.items())},
		"missing_files": missing,
		"missing_sprites_and_templates": missing_sprites,
		"known_missing": sorted(n for n in missing if n in known),
		"unknown_missing": unknown,
		"unreferenced_bundle_files": sorted(set(bundle) - set(reached)),
	}
	os.makedirs(out_dir, exist_ok=True)
	path = os.path.join(out_dir, "skin-closure-%s-%s.json" % (product, skin))
	with open(path, "w") as f:
		json.dump(record, f, indent=1, sort_keys=True)
		f.write("\n")
	counts = {ext: sum(1 for n in reached if n.endswith(ext)) for ext in SKIN_EXTS}
	print("%s %s/%s: reached %d of %d bundled (%s); missing files %s; missing sprites/templates %s -> %s" % (
		"FAIL" if unknown or missing_sprites else "PASS", product, skin, len(reached), len(bundle),
		" ".join("%s=%d" % (e[1:], c) for e, c in counts.items()),
		missing or "none", missing_sprites or "none", path))
	return record


# ---- evidence that each recorded missing asset is never loaded. Each check reads the
# code the claim rests on, so the exception fails once that code changes.

def _contains(source_root, rel, needles):
	text = read_text(os.path.join(source_root, rel))
	return ["%s lacks %r" % (rel, n) for n in needles if n not in text]


def evidence_folder_open(source_root):
	problems = []
	pd = os.path.join(source_root, "framework", "juce", "jucePluginData")
	refs = []
	for name in sorted(os.listdir(pd)):
		if name.endswith((".rml", ".rcss")) and "folder-open.png" in read_text(os.path.join(pd, name)):
			refs.append(name)
	if refs != ["tus_patchmanager.rml"]:
		problems.append("referenced from %s, expected only tus_patchmanager.rml" % refs)
	text = XML_COMMENT.sub("", read_text(os.path.join(pd, "tus_patchmanager.rml")))
	# the reference sits in the first <treenode> of a <tree>, on its id="add" image
	tags = StartTags(text).tags
	seen_tree = False
	first_node_seen = False
	in_first_node = False
	found = False
	for tag, attrs in tags:
		if tag == "tree":
			seen_tree, first_node_seen, in_first_node = True, False, False
		elif tag == "treenode" and seen_tree:
			in_first_node = not first_node_seen
			first_node_seen = True
		elif tag == "img" and attrs.get("src") == "folder-open.png":
			found = in_first_node and attrs.get("id") == "add"
	if not found:
		problems.append("folder-open.png is not the id=add image of a <tree>'s first <treenode>")
	# ElemTree keeps its first treenode as the clone template and hides it
	problems += _contains(source_root, "framework/juce/juceRmlUi/rmlElemTree.cpp",
		["m_template = dynamic_cast<ElemTreeNode*>(_child);",
		 "m_template->SetProperty(Rml::PropertyId::Display, Rml::Style::Display::None);"])
	# each clone's add image gets its src from setCanAdd as the child is added, before layout
	problems += _contains(source_root, "framework/juce/jucePluginEditorLib/patchmanagerUiRml/treeNode.cpp",
		['if (_child->GetId() == "add")', "setCanAdd(m_canAdd);", 'm_elemAdd->SetAttribute("src", _image);'])
	return problems


def evidence_white2_led(source_root):
	problems = []
	skin = os.path.join(source_root, "ronaldo", "je8086", "jeJucePlugin", "skins", "jeTrancy")
	css = CSS_COMMENT.sub("", read_text(os.path.join(skin, "jeTrancy.rcss")))
	# every rule that draws a button_white2_led sprite is selected by .btWhite2Led alone
	for selectors, body in re.findall(r'([^{}@]+)\{([^{}]*)\}', css):
		if "image(button_white2_led_" in body:
			for sel in selectors.split(","):
				if not re.fullmatch(r'\s*\.btWhite2Led(:[\w-]+)?\s*', sel):
					problems.append("rule %r draws the sprite" % sel.strip())
	# and nothing sets that class: no skin document, script or source file names it
	for dirpath, dirnames, filenames in os.walk(source_root):
		dirnames[:] = [d for d in dirnames if d not in ("3rdparty", ".git")]
		for name in filenames:
			if name.endswith((".rml", ".lua", ".cpp", ".h", ".mm", ".json")) and "btWhite2Led" in read_text(os.path.join(dirpath, name)):
				problems.append("%s names btWhite2Led" % os.path.relpath(os.path.join(dirpath, name), source_root))
	return problems


EXCEPTION_EVIDENCE = {
	"folder-open.png": evidence_folder_open,
	"button_white2_led.png": evidence_white2_led,
}
EVIDENCE_SUMMARY = {
	"folder-open.png": "the id=add image of the patch manager's template treenode; ElemTree hides that template "
		"(rmlElemTree.cpp) and every clone's src is replaced by TreeElem::setCanAdd as the image is added (treeNode.cpp)",
	"button_white2_led.png": "only .btWhite2Led rules in jeTrancy.rcss draw its sprites, and no document, script or "
		"source file sets that class",
}


def main():
	global args
	ap = argparse.ArgumentParser()
	ap.add_argument("--source-root", required=True, help="the repository's source/ directory")
	ap.add_argument("--out", required=True, help="directory for the skin-closure-*.json receipts")
	ap.add_argument("--known", action="append", default=[],
		help="a missing file name already recorded with its reason; reported, not failed")
	ap.add_argument("--control", help="a fixture directory: <dir>/CMakeLists.txt with addSkin, <dir>/pd as plugin data;"
		" the run must find exactly --control-expect missing references there")
	ap.add_argument("--control-expect", action="append", default=[])
	args = ap.parse_args()

	failures = 0
	if args.control:
		pd = plugin_data_files(os.path.join(args.control, "pd"))
		skins = registered_skins(args.control)
		if not skins:
			print("FAIL control: no addSkin() in %s" % args.control)
			return 1
		found = set()
		for s in skins:
			rec = check_skin(*s, pd, os.path.join(args.out, "control"), set())
			found |= set(rec["missing_files"]) | set(rec["missing_sprites_and_templates"])
		ok = found == set(args.control_expect)
		print("%s SK-1 control: the broken fixture's missing references read %s (expected %s)" % (
			"PASS" if ok else "FAIL", sorted(found), sorted(args.control_expect)))
		failures += 0 if ok else 1

	pd = plugin_data_files(os.path.join(args.source_root, "framework", "juce", "jucePluginData"))
	# products live outside framework/, which holds this check's own control fixture
	skins = registered_skins(args.source_root, ("3rdparty", ".git", "framework"))
	# count control: the source tree registers seventeen skins since upstream 2.2.29 added its new products (seven
	# before, over six plug-ins)
	print("%s SK-1: %d registered skins found" % ("PASS" if len(skins) == 17 else "FAIL", len(skins)))
	failures += 0 if len(skins) == 17 else 1
	known = set(args.known)
	all_missing = set()
	for s in skins:
		rec = check_skin(*s, pd, args.out, known)
		all_missing |= set(rec["missing_files"])
		if rec["unknown_missing"] or rec["missing_sprites_and_templates"]:
			failures += 1
	# the known list is exact: an exception that no longer occurs is stale, and any other
	# missing file already failed its skin above
	ok = all_missing == known
	print("%s SK-1: the missing files across all skins are exactly the recorded exceptions (%s; recorded %s)" % (
		"PASS" if ok else "FAIL", sorted(all_missing), sorted(known)))
	failures += 0 if ok else 1
	for name in sorted(known):
		evidence = EXCEPTION_EVIDENCE.get(name)
		if not evidence:
			print("FAIL SK-1 exception %s: no evidence check that it is never loaded" % name)
			failures += 1
			continue
		problems = evidence(args.source_root)
		print("%s SK-1 exception %s: never loaded at runtime, upstream defect (%s)" % (
			"FAIL" if problems else "PASS", name, "; ".join(problems) if problems else EVIDENCE_SUMMARY[name]))
		failures += 1 if problems else 0
	print("%s: %d failure(s)" % ("FAILED" if failures else "OK", failures))
	return 1 if failures else 0


if __name__ == "__main__":
	sys.exit(main())
