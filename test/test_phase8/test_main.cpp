#include <unity.h>

#include <array>
#include <cstdint>
#include <string>

#include "app/LocalControl.hpp"
#include "app/Protocol.hpp"
#include "app/Telemetry.hpp"

using namespace app;

namespace {

SensorSnapshot validSnapshot() {
  SensorSnapshot snapshot = makeInvalidSnapshot();
  TEST_ASSERT_TRUE(setNumberReading(snapshot, Metric::Temperature, 24.6));
  TEST_ASSERT_TRUE(setNumberReading(snapshot, Metric::Humidity, 55.0));
  TEST_ASSERT_TRUE(setNumberReading(snapshot, Metric::Pressure, 1013.2));
  TEST_ASSERT_TRUE(setNumberReading(snapshot, Metric::Illuminance, 120.0));
  setPresenceReading(snapshot, true);
  return snapshot;
}

void enterPowerMenu(LocalPanel& panel, DeviceState& state, std::uint32_t t) {
  TEST_ASSERT_TRUE(
      panel.onButton(PanelButton::B3, t, state).pageChanged);  // reset confirm
  TEST_ASSERT_TRUE(
      panel.onButton(PanelButton::B3, t + 1, state).pageChanged);  // power
  TEST_ASSERT_TRUE(panel.page() == PanelPage::PowerMenu);
}

void enterColorMenu(LocalPanel& panel, DeviceState& state, std::uint32_t t) {
  enterPowerMenu(panel, state, t);
  TEST_ASSERT_TRUE(
      panel.onButton(PanelButton::B3, t + 2, state).pageChanged);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::ColorMenu);
}

void enterBrightnessMenu(LocalPanel& panel, DeviceState& state,
                         std::uint32_t t) {
  enterColorMenu(panel, state, t);
  TEST_ASSERT_TRUE(
      panel.onButton(PanelButton::B3, t + 3, state).pageChanged);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::BrightnessMenu);
}

bool contains(const std::string& text, const char* needle) {
  return text.find(needle) != std::string::npos;
}

}  // namespace

void test_debouncer_accepts_only_a_stable_released_to_pressed_edge() {
  ButtonDebouncer debouncer(40);
  TEST_ASSERT_FALSE(debouncer.update(false, 0));
  TEST_ASSERT_FALSE(debouncer.update(true, 5));
  TEST_ASSERT_FALSE(debouncer.update(true, 44));  // only 39 ms pressed
  TEST_ASSERT_TRUE(debouncer.update(true, 45));
  TEST_ASSERT_FALSE(debouncer.update(true, 200));  // one event per press
  TEST_ASSERT_FALSE(debouncer.update(false, 220));
  TEST_ASSERT_FALSE(debouncer.update(false, 260));  // release is not an event
  TEST_ASSERT_FALSE(debouncer.update(true, 270));
  TEST_ASSERT_TRUE(debouncer.update(true, 310));
}

void test_debouncer_treats_a_pressed_power_on_state_as_already_held() {
  ButtonDebouncer debouncer(40);
  TEST_ASSERT_FALSE(debouncer.update(true, 0));
  TEST_ASSERT_FALSE(debouncer.update(true, 500));
  TEST_ASSERT_FALSE(debouncer.update(false, 501));
  TEST_ASSERT_FALSE(debouncer.update(false, 540));
  TEST_ASSERT_FALSE(debouncer.update(false, 541));  // release becomes stable
  TEST_ASSERT_FALSE(debouncer.update(true, 542));
  TEST_ASSERT_FALSE(debouncer.update(true, 581));  // 39 ms
  TEST_ASSERT_TRUE(debouncer.update(true, 582));
}

void test_debouncer_bounce_restarts_the_candidate_window() {
  ButtonDebouncer debouncer(40);
  TEST_ASSERT_FALSE(debouncer.update(false, 0));
  TEST_ASSERT_FALSE(debouncer.update(true, 10));
  TEST_ASSERT_FALSE(debouncer.update(false, 20));
  TEST_ASSERT_FALSE(debouncer.update(true, 30));
  TEST_ASSERT_FALSE(debouncer.update(true, 69));
  TEST_ASSERT_TRUE(debouncer.update(true, 70));
  TEST_ASSERT_FALSE(debouncer.update(false, 80));
  TEST_ASSERT_FALSE(debouncer.update(false, 100));
  TEST_ASSERT_FALSE(debouncer.update(false, 120));
}

void test_dashboard_ignores_b1_and_b2() {
  LocalPanel panel;
  DeviceState state;
  const PanelAction first = panel.onButton(PanelButton::B1, 100, state);
  const PanelAction second = panel.onButton(PanelButton::B2, 110, state);
  TEST_ASSERT_FALSE(first.pageChanged);
  TEST_ASSERT_FALSE(first.stateChanged);
  TEST_ASSERT_FALSE(first.clearProvisioning);
  TEST_ASSERT_FALSE(second.pageChanged);
  TEST_ASSERT_FALSE(second.stateChanged);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
}

void test_b3_cycles_through_all_local_pages_and_back() {
  LocalPanel panel;
  DeviceState state;
  std::uint32_t t = 100;
  const PanelPage expected[] = {PanelPage::ResetConfirm, PanelPage::PowerMenu,
                                PanelPage::ColorMenu, PanelPage::BrightnessMenu,
                                PanelPage::Dashboard};
  for (const PanelPage page : expected) {
    const PanelAction action = panel.onButton(PanelButton::B3, t, state);
    TEST_ASSERT_TRUE(action.pageChanged);
    TEST_ASSERT_FALSE(action.stateChanged);
    TEST_ASSERT_TRUE(panel.page() == page);
    t += 10;
  }
}

void test_reset_confirm_b1_requests_clearing_without_changing_light_state() {
  LocalPanel panel;
  DeviceState state;
  state.ambientPower = true;
  state.ambientBrightness = 50;
  panel.onButton(PanelButton::B3, 100, state);
  const PanelAction action = panel.onButton(PanelButton::B1, 120, state);
  TEST_ASSERT_TRUE(action.clearProvisioning);
  TEST_ASSERT_TRUE(action.pageChanged);
  TEST_ASSERT_FALSE(action.stateChanged);
  TEST_ASSERT_TRUE(state.ambientPower);
  TEST_ASSERT_EQUAL_INT(50, state.ambientBrightness);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
}

void test_reset_confirm_b2_cancels_back_to_dashboard() {
  LocalPanel panel;
  DeviceState state;
  panel.onButton(PanelButton::B3, 100, state);
  const PanelAction action = panel.onButton(PanelButton::B2, 120, state);
  TEST_ASSERT_FALSE(action.clearProvisioning);
  TEST_ASSERT_FALSE(action.stateChanged);
  TEST_ASSERT_TRUE(action.pageChanged);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
}

void test_reset_confirm_b3_moves_to_power_menu() {
  LocalPanel panel;
  DeviceState state;
  panel.onButton(PanelButton::B3, 100, state);
  const PanelAction action = panel.onButton(PanelButton::B3, 120, state);
  TEST_ASSERT_FALSE(action.clearProvisioning);
  TEST_ASSERT_TRUE(action.pageChanged);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::PowerMenu);
}

void test_power_menu_b2_turns_ambient_light_on() {
  LocalPanel panel;
  DeviceState state;
  enterPowerMenu(panel, state, 100);
  const PanelAction action = panel.onButton(PanelButton::B2, 200, state);
  TEST_ASSERT_TRUE(action.stateChanged);
  TEST_ASSERT_TRUE(action.pageChanged);
  TEST_ASSERT_TRUE(state.ambientPower);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
}

void test_power_menu_b1_turns_ambient_light_off() {
  LocalPanel panel;
  DeviceState state;
  state.ambientPower = true;
  enterPowerMenu(panel, state, 100);
  const PanelAction action = panel.onButton(PanelButton::B1, 200, state);
  TEST_ASSERT_TRUE(action.stateChanged);
  TEST_ASSERT_FALSE(state.ambientPower);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
}

void test_power_menu_confirming_current_value_reports_no_state_change() {
  LocalPanel panel;
  DeviceState state;
  state.ambientPower = true;
  enterPowerMenu(panel, state, 100);
  const PanelAction action = panel.onButton(PanelButton::B2, 200, state);
  TEST_ASSERT_FALSE(action.stateChanged);
  TEST_ASSERT_TRUE(action.pageChanged);
  TEST_ASSERT_TRUE(state.ambientPower);
}

void test_color_menu_b2_previews_and_b1_confirms_a_preset() {
  LocalPanel panel;
  DeviceState state;
  enterColorMenu(panel, state, 100);
  TEST_ASSERT_EQUAL_UINT32(7, panel.colorIndex());  // white is the default
  const PanelAction next = panel.onButton(PanelButton::B2, 110, state);
  TEST_ASSERT_FALSE(next.stateChanged);
  TEST_ASSERT_EQUAL_UINT32(0, panel.colorIndex());
  TEST_ASSERT_EQUAL_INT(255, state.ambientRed);
  TEST_ASSERT_EQUAL_INT(255, state.ambientGreen);
  TEST_ASSERT_EQUAL_INT(255, state.ambientBlue);

  const PanelAction confirm = panel.onButton(PanelButton::B1, 120, state);
  TEST_ASSERT_TRUE(confirm.stateChanged);
  TEST_ASSERT_TRUE(confirm.pageChanged);
  TEST_ASSERT_EQUAL_INT(255, state.ambientRed);
  TEST_ASSERT_EQUAL_INT(0, state.ambientGreen);
  TEST_ASSERT_EQUAL_INT(0, state.ambientBlue);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
}

void test_color_menu_reopens_at_the_closest_preset() {
  LocalPanel panel;
  DeviceState state;
  state.ambientRed = 0;
  state.ambientGreen = 255;
  state.ambientBlue = 255;
  enterColorMenu(panel, state, 100);
  TEST_ASSERT_EQUAL_UINT32(4, panel.colorIndex());  // cyan
  TEST_ASSERT_TRUE(contains(buildPanelLines(state, validSnapshot(), panel)[1],
                            "CYAN 5/8"));
}

void test_color_menu_b3_opens_brightness_without_changing_the_color() {
  LocalPanel panel;
  DeviceState state;
  enterColorMenu(panel, state, 100);
  panel.onButton(PanelButton::B2, 110, state);  // preview red, not confirmed
  const PanelAction action = panel.onButton(PanelButton::B3, 120, state);
  TEST_ASSERT_FALSE(action.stateChanged);
  TEST_ASSERT_TRUE(action.pageChanged);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::BrightnessMenu);
  TEST_ASSERT_EQUAL_INT(255, state.ambientRed);
  TEST_ASSERT_EQUAL_INT(255, state.ambientGreen);
  TEST_ASSERT_EQUAL_INT(255, state.ambientBlue);
}

void test_brightness_menu_b2_previews_and_b1_confirms_a_level() {
  LocalPanel panel;
  DeviceState state;
  enterBrightnessMenu(panel, state, 100);
  TEST_ASSERT_EQUAL_UINT32(4, panel.brightnessIndex());  // 100%
  panel.onButton(PanelButton::B2, 110, state);
  TEST_ASSERT_EQUAL_UINT32(0, panel.brightnessIndex());
  TEST_ASSERT_EQUAL_INT(100, state.ambientBrightness);
  const PanelAction confirm = panel.onButton(PanelButton::B1, 120, state);
  TEST_ASSERT_TRUE(confirm.stateChanged);
  TEST_ASSERT_TRUE(confirm.pageChanged);
  TEST_ASSERT_EQUAL_INT(10, state.ambientBrightness);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
}

void test_brightness_menu_b3_returns_to_dashboard_without_applying() {
  LocalPanel panel;
  DeviceState state;
  enterBrightnessMenu(panel, state, 100);
  panel.onButton(PanelButton::B2, 110, state);
  const PanelAction action = panel.onButton(PanelButton::B3, 120, state);
  TEST_ASSERT_FALSE(action.stateChanged);
  TEST_ASSERT_TRUE(action.pageChanged);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
  TEST_ASSERT_EQUAL_INT(100, state.ambientBrightness);
}

void test_brightness_menu_snaps_to_the_nearest_offered_level() {
  LocalPanel panel;
  DeviceState state;
  state.ambientBrightness = 60;
  enterBrightnessMenu(panel, state, 100);
  TEST_ASSERT_EQUAL_UINT32(2, panel.brightnessIndex());  // 50 is closer than 75
}

void test_timeout_returns_an_open_menu_to_dashboard_at_15_seconds() {
  LocalPanel panel;
  DeviceState state;
  panel.onButton(PanelButton::B3, 1000, state);
  TEST_ASSERT_TRUE(panel.page() == PanelPage::ResetConfirm);
  TEST_ASSERT_FALSE(panel.tick(15999));
  TEST_ASSERT_TRUE(panel.page() == PanelPage::ResetConfirm);
  TEST_ASSERT_TRUE(panel.tick(16000));
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
  TEST_ASSERT_FALSE(panel.tick(50000));  // no further transitions on dashboard
}

void test_button_interaction_restarts_the_timeout_window() {
  LocalPanel panel;
  DeviceState state;
  panel.onButton(PanelButton::B3, 1000, state);   // reset confirm
  panel.onButton(PanelButton::B2, 5000, state);   // cancel
  panel.onButton(PanelButton::B3, 6000, state);   // reset confirm again
  TEST_ASSERT_FALSE(panel.tick(20999));
  TEST_ASSERT_TRUE(panel.tick(21000));
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
}

void test_reset_restores_default_page_and_indices() {
  LocalPanel panel;
  DeviceState state;
  enterColorMenu(panel, state, 100);
  panel.onButton(PanelButton::B2, 110, state);
  panel.reset();
  TEST_ASSERT_TRUE(panel.page() == PanelPage::Dashboard);
  TEST_ASSERT_EQUAL_UINT32(7, panel.colorIndex());
  TEST_ASSERT_EQUAL_UINT32(4, panel.brightnessIndex());
}

void test_dashboard_lines_show_the_sensor_readings_and_light_state() {
  LocalPanel panel;
  DeviceState state;
  state.fanPower = true;
  state.ambientPower = true;
  state.ambientBrightness = 75;
  const auto lines = buildPanelLines(state, validSnapshot(), panel);
  TEST_ASSERT_TRUE(lines[0] == "SmartHomeHub");
  TEST_ASSERT_TRUE(lines[1] == "T:24.6C H:55.0%");
  TEST_ASSERT_TRUE(lines[2] == "P:1013hPa L:120lx");
  TEST_ASSERT_TRUE(lines[3] == "Presence: YES");
  TEST_ASSERT_TRUE(lines[4] == "FAN:ON AMB:ON 75%");
  TEST_ASSERT_TRUE(lines[5] == "RGB:255,255,255");
  TEST_ASSERT_TRUE(lines[6] == "B3: MENU");
  TEST_ASSERT_TRUE(lines[7].empty());
}

void test_dashboard_lines_show_placeholders_for_invalid_readings() {
  LocalPanel panel;
  DeviceState state;
  const auto lines = buildPanelLines(state, makeInvalidSnapshot(), panel);
  TEST_ASSERT_TRUE(lines[1] == "T:-- H:--");
  TEST_ASSERT_TRUE(lines[2] == "P:-- L:--");
  TEST_ASSERT_TRUE(lines[3] == "Presence: --");
}

void test_dashboard_lines_show_a_valid_absence_of_presence() {
  LocalPanel panel;
  DeviceState state;
  SensorSnapshot snapshot = validSnapshot();
  setPresenceReading(snapshot, false);
  const auto lines = buildPanelLines(state, snapshot, panel);
  TEST_ASSERT_TRUE(lines[3] == "Presence: NO");
}

void test_reset_confirmation_explains_that_it_clears_network_config() {
  LocalPanel panel;
  DeviceState state;
  panel.onButton(PanelButton::B3, 100, state);
  const auto lines = buildPanelLines(state, validSnapshot(), panel);
  TEST_ASSERT_TRUE(lines[0] == "RESET WIFI CONFIG?");
  TEST_ASSERT_TRUE(lines[3] == "B1: CONFIRM");
  TEST_ASSERT_TRUE(lines[4] == "B2: CANCEL");
  TEST_ASSERT_TRUE(contains(lines[1], "Clears"));
}

void test_menus_render_the_preview_values_and_button_legends() {
  LocalPanel panel;
  DeviceState state;
  enterPowerMenu(panel, state, 100);
  auto lines = buildPanelLines(state, validSnapshot(), panel);
  TEST_ASSERT_TRUE(lines[0] == "AMBIENT LIGHT");
  TEST_ASSERT_TRUE(lines[2] == "Now: OFF");
  TEST_ASSERT_TRUE(lines[3] == "B2: TURN ON");
  TEST_ASSERT_TRUE(lines[4] == "B1: TURN OFF");

  panel.reset();
  enterColorMenu(panel, state, 200);
  panel.onButton(PanelButton::B2, 210, state);
  lines = buildPanelLines(state, validSnapshot(), panel);
  TEST_ASSERT_TRUE(lines[1] == "RED 1/8");
  TEST_ASSERT_TRUE(lines[2] == "R:255 G:0 B:0");
  TEST_ASSERT_TRUE(lines[3] == "B2: NEXT COLOR");

  panel.reset();
  enterBrightnessMenu(panel, state, 300);
  panel.onButton(PanelButton::B2, 310, state);
  lines = buildPanelLines(state, validSnapshot(), panel);
  TEST_ASSERT_TRUE(lines[1] == "LEVEL: 10%");
  TEST_ASSERT_TRUE(lines[2] == "[#---------]");
  TEST_ASSERT_TRUE(lines[3] == "B2: NEXT LEVEL");
}

void test_every_menu_page_fits_the_21_column_display_width() {
  LocalPanel panel;
  DeviceState state;
  std::uint32_t t = 100;
  for (int page = 0; page < 5; ++page) {
    const auto lines = buildPanelLines(state, validSnapshot(), panel);
    for (const std::string& line : lines) {
      TEST_ASSERT_TRUE(line.size() <= 21);
    }
    panel.onButton(PanelButton::B3, t, state);
    t += 10;
  }
}

void test_local_color_and_brightness_option_tables_are_well_formed() {
  TEST_ASSERT_EQUAL_UINT32(8, kLocalColorOptions.size());
  TEST_ASSERT_TRUE(std::string(kLocalColorOptions[0].name) == "RED");
  TEST_ASSERT_TRUE(std::string(kLocalColorOptions[7].name) == "WHITE");
  TEST_ASSERT_EQUAL_UINT32(5, kLocalBrightnessOptions.size());
  TEST_ASSERT_EQUAL_INT(10, kLocalBrightnessOptions[0]);
  TEST_ASSERT_EQUAL_INT(100, kLocalBrightnessOptions[4]);
  TEST_ASSERT_EQUAL_UINT32(15000, kLocalPanelTimeoutMs);
  TEST_ASSERT_EQUAL_UINT32(40, kLocalButtonDebounceMs);
}

void setUp(void) {}

void tearDown(void) {}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_debouncer_accepts_only_a_stable_released_to_pressed_edge);
  RUN_TEST(test_debouncer_treats_a_pressed_power_on_state_as_already_held);
  RUN_TEST(test_debouncer_bounce_restarts_the_candidate_window);
  RUN_TEST(test_dashboard_ignores_b1_and_b2);
  RUN_TEST(test_b3_cycles_through_all_local_pages_and_back);
  RUN_TEST(test_reset_confirm_b1_requests_clearing_without_changing_light_state);
  RUN_TEST(test_reset_confirm_b2_cancels_back_to_dashboard);
  RUN_TEST(test_reset_confirm_b3_moves_to_power_menu);
  RUN_TEST(test_power_menu_b2_turns_ambient_light_on);
  RUN_TEST(test_power_menu_b1_turns_ambient_light_off);
  RUN_TEST(test_power_menu_confirming_current_value_reports_no_state_change);
  RUN_TEST(test_color_menu_b2_previews_and_b1_confirms_a_preset);
  RUN_TEST(test_color_menu_reopens_at_the_closest_preset);
  RUN_TEST(test_color_menu_b3_opens_brightness_without_changing_the_color);
  RUN_TEST(test_brightness_menu_b2_previews_and_b1_confirms_a_level);
  RUN_TEST(test_brightness_menu_b3_returns_to_dashboard_without_applying);
  RUN_TEST(test_brightness_menu_snaps_to_the_nearest_offered_level);
  RUN_TEST(test_timeout_returns_an_open_menu_to_dashboard_at_15_seconds);
  RUN_TEST(test_button_interaction_restarts_the_timeout_window);
  RUN_TEST(test_reset_restores_default_page_and_indices);
  RUN_TEST(test_dashboard_lines_show_the_sensor_readings_and_light_state);
  RUN_TEST(test_dashboard_lines_show_placeholders_for_invalid_readings);
  RUN_TEST(test_dashboard_lines_show_a_valid_absence_of_presence);
  RUN_TEST(test_reset_confirmation_explains_that_it_clears_network_config);
  RUN_TEST(test_menus_render_the_preview_values_and_button_legends);
  RUN_TEST(test_every_menu_page_fits_the_21_column_display_width);
  RUN_TEST(test_local_color_and_brightness_option_tables_are_well_formed);
  return UNITY_END();
}
