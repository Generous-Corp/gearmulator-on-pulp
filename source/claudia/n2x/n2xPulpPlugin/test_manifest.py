"""Contract tests for the declarative native Nodal control manifest."""
import json
from pathlib import Path


ROOT = Path(__file__).parent
MANIFEST = ROOT / "nodal_ui_manifest.json"
HEADER = ROOT / "nodal_ui_manifest.hpp"
EXPECTED_IDS = (
    "portamento", "lfo1_rate", "lfo1_waveform", "lfo1_dest", "lfo1_level",
    "lfo2_rate", "lfo2_dest", "arp_range", "mod_env_attack", "mod_env_decay",
    "mod_env_dest", "mod_env_level", "osc1_waveform", "osc2_waveform",
    "osc2_pitch", "osc2_pitch_fine", "fm_depth", "osc2_keytrack", "pulse_width",
    "sync", "mix", "amp_env_attack", "amp_env_decay", "amp_env_sustain",
    "amp_env_release", "filter_env_attack", "filter_env_decay", "filter_env_sustain",
    "filter_env_release", "filter_type", "cutoff", "resonance", "filter_env_amount",
    "filter_velocity", "filter_keytrack", "distortion", "auto", "mix_secondary", "output",
    "voice_mode", "modwheel_dest", "unison", "octave_shift",
    "o2_pitch_sens", "o2_pitch_fine_sens", "mix_sens", "cutoff_sens", "resonance_sens",
    "filter_env_amount_sens", "pw_sens", "fm_depth_sens", "filter_env_a_sens", "filter_env_d_sens",
    "filter_env_s_sens", "filter_env_r_sens", "amp_env_a_sens", "amp_env_d_sens", "amp_env_s_sens",
    "amp_env_r_sens", "portamento_sens", "gain_sens", "mod_env_a_sens", "mod_env_d_sens",
    "mod_env_level_sens", "lfo1_rate_sens", "lfo1_level_sens", "lfo2_rate_sens", "arp_range_sens",
)


def test_manifest_is_complete_and_bounded():
    data = json.loads(MANIFEST.read_text())
    controls = data["controls"]
    assert data["schema_version"] == 1
    assert tuple(c["id"] for c in controls) == EXPECTED_IDS
    assert len(controls) == 68
    assert len({c["id"] for c in controls}) == 68
    assert [c.get("alias_of") for c in controls if c["id"] == "mix_secondary"] == ["mix"]
    assert sum(c.get("alias_of") is None for c in controls) == 67
    assert all(0 <= c["cc"] <= 127 for c in controls)
    discrete = {c["id"]: c.get("options", []) for c in controls if c["kind"] in {"toggle", "dropdown"}}
    assert discrete["lfo1_waveform"] == ["0", "1", "2", "3", "4"]
    assert discrete["filter_type"] == ["0", "1", "2", "3", "4", "5"]
    assert next(c for c in controls if c["id"] == "osc2_pitch")["default"] == 72
    assert next(c for c in controls if c["id"] == "osc2_pitch_fine")["default"] == 67
    assert next(c for c in controls if c["id"] == "mix")["default"] == 64
    assert next(c for c in controls if c["id"] == "cutoff")["default"] == 100
    assert next(c for c in controls if c["id"] == "mod_env_decay")["default"] == 0
    assert next(c for c in controls if c["id"] == "mod_env_level")["default"] == 0
    assert next(c for c in controls if c["id"] == "output")["default"] == 127
    assert next(c for c in controls if c["id"] == "voice_mode")["options"] == ["0", "1", "2"]
    assert next(c for c in controls if c["id"] == "modwheel_dest")["options"] == [str(i) for i in range(5)]
    assert next(c for c in controls if c["id"] == "unison")["options"] == ["0", "1"]
    assert next(c for c in controls if c["id"] == "octave_shift")["default"] == 2
    sensitivity = [c for c in controls if c.get("single_param") is not None]
    assert len(sensitivity) == 25
    assert {c["value_min"] for c in sensitivity} == {-128}
    assert {c["value_max"] for c in sensitivity} == {127}
    assert [c["single_param"] for c in sensitivity] == list(range(25, 50))
    assert next(c for c in controls if c["id"] == "lfo2_dest")["options"] == [str(i) for i in range(9)]
    assert next(c for c in controls if c["id"] == "filter_keytrack")["kind"] == "dropdown"
    assert next(c for c in controls if c["id"] == "filter_keytrack")["options"] == [str(i) for i in range(4)]
    assert next(c for c in controls if c["id"] == "distortion")["kind"] == "toggle"
    assert next(c for c in controls if c["id"] == "auto")["options"] == [str(i) for i in range(5)]
    assert all(discrete[c["id"]] for c in controls if c["kind"] in {"toggle", "dropdown"})
    assert all(c["w"] > 0 and c["h"] > 0 for c in controls)
    assert all(0 <= c["x"] < 800 and 0 <= c["y"] < 480 for c in controls)


def test_generated_native_table_has_same_identity_contract():
    source = HEADER.read_text()
    assert "std::array<NodalUiSpec, 68> kNodalUiManifest" in source
    assert "static_assert(kNodalUiManifest.size() == 68)" in source
    assert '"0,1"' in source
    assert '"0,1,2,3,4,5"' in source
    for identifier in EXPECTED_IDS:
        assert source.count(f'"{identifier}"') == 1, identifier


if __name__ == "__main__":
    test_manifest_is_complete_and_bounded()
    test_generated_native_table_has_same_identity_contract()
    print("native Nodal manifest tests: PASS (68 controls)")

