import json
import pathlib
import unittest


INPUT = pathlib.Path(__file__).resolve().parents[1] / "driver" / "resources" / "input"
STEAMLINK = pathlib.Path(__file__).resolve().parents[1] / "steamlink"


class InputBindingsTest(unittest.TestCase):
    def test_bindings_reference_exposed_controller_components(self):
        profile = json.loads((INPUT / "kitvr_controller_profile.json").read_text())
        self.assertEqual(profile["controller_type"], "kitvr_touch")
        legacy = profile["legacy_binding"].replace("{kitvr}/input/", "")
        system = next(
            item["binding_url"] for item in profile["default_bindings"]
            if item["app_key"] == "openvr.component.vrcompositor"
        )
        for filename in (legacy, system):
            bindings = json.loads((INPUT / filename).read_text())
            self.assertEqual(bindings["controller_type"], profile["controller_type"])
            for action_set in bindings["bindings"].values():
                for entry in action_set.get("sources", []) + action_set.get("poses", []):
                    path = entry["path"]
                    self.assertTrue(path.startswith(("/user/hand/left/", "/user/hand/right/")))
                    component = path[path.index("/", len("/user/hand/")):]
                    self.assertIn(component, profile["input_source"])

    def test_legacy_bindings_cover_both_hands(self):
        bindings = json.loads((INPUT / "legacy_bindings_kitvr_touch.json").read_text())
        legacy = bindings["bindings"]["/actions/legacy"]
        paths = {source["path"] for source in legacy["sources"]}
        poses = {pose["path"] for pose in legacy["poses"]}
        for hand in ("left", "right"):
            self.assertIn(f"/user/hand/{hand}/pose/raw", poses)
            for control in ("trigger", "grip", "joystick", "primary", "secondary"):
                self.assertIn(f"/user/hand/{hand}/input/{control}", paths)

    def test_dashboard_mouse_has_distinct_pinch_and_grip_actions(self):
        bindings = json.loads((INPUT / "vrcompositor_bindings_kitvr_touch.json").read_text())
        poses = {pose["path"] for pose in bindings["bindings"]["/actions/lasermouse"]["poses"]}
        for hand in ("left", "right"):
            self.assertIn(f"/user/hand/{hand}/pose/aim", poses)
        sources = bindings["bindings"]["/actions/lasermouse"]["sources"]
        clicks = {
            source["path"]: source["inputs"]["click"]["output"]
            for source in sources
        }
        for hand in ("left", "right"):
            self.assertEqual(clicks[f"/user/hand/{hand}/input/trigger"],
                             "/actions/lasermouse/in/leftclick")
            self.assertEqual(clicks[f"/user/hand/{hand}/input/grip"],
                             "/actions/lasermouse/in/rightclick")

    def test_steam_link_resource_driver_profiles_supported_quest_products(self):
        manifest = json.loads((STEAMLINK / "driver.vrdrivermanifest").read_text())
        settings = json.loads(
            (STEAMLINK / "resources/settings/default.vrsettings").read_text()
        )
        self.assertTrue(manifest["resourceOnly"])
        self.assertEqual(manifest["name"], "kitvr_steamlink")

        profile_path = "input/kitvr_steamlink_controller_profile.json"
        profile = json.loads((STEAMLINK / "resources" / profile_path).read_text())
        self.assertEqual(profile["controller_type"], "kitvr_steamlink_touch")
        self.assertEqual(profile["resource_root"], manifest["name"])
        self.assertEqual(profile["driver_name"], manifest["name"])

        for product in ("hollywood", "eureka", "panther", "seacliff"):
            hmd = settings[f"vrlink_{product}"]
            self.assertTrue(hmd["enable"])
            self.assertEqual(hmd["resourceRoot"], manifest["name"])
            self.assertEqual(hmd["inputProfilePath"], f"{{{manifest['name']}}}/{profile_path}")
            self.assertEqual(hmd["controllerType"], profile["controller_type"])
            for hand in ("left", "right"):
                controller = settings[f"vrlink_{product}_controller_{hand}"]
                self.assertEqual(controller["controllerType"], profile["controller_type"])
                self.assertEqual(controller["inputProfilePath"], hmd["inputProfilePath"])

        for binding in profile["default_bindings"]:
            filename = binding["binding_url"]
            bindings = json.loads((STEAMLINK / "resources/input" / filename).read_text())
            self.assertEqual(bindings["controller_type"], profile["controller_type"])


if __name__ == "__main__":
    unittest.main()
