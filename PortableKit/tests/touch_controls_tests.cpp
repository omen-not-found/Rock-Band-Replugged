// The on-screen touch controls' layout, fingers and stick, without a screen.
#include "input/touch_controls.hpp"
#include "input/touch_play.hpp"

#include <cmath>
#include <iostream>
#include <tuple>

namespace {
using namespace portablekit::input::touch;

int failures{};

void check(bool condition, const char *message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

const Circle &at(const Layout &layout, Control control) { return layout.controls[static_cast<std::size_t>(control)]; }

void test_layout_fits(float width, float height, Insets insets, float size, const char *what) {
    const Layout layout = make_layout(width, height, insets, size);
    bool inside = true;
    for (const Circle &c : layout.controls)
        inside = inside && c.centre.x - c.radius >= insets.left - 0.5f &&
                 c.centre.x + c.radius <= width - insets.right + 0.5f && c.centre.y - c.radius >= insets.top - 0.5f &&
                 c.centre.y + c.radius <= height - insets.bottom + 0.5f;
    check(inside, what);
    bool apart = true;
    for (std::size_t i = 0; i < kControls; ++i)
        for (std::size_t j = i + 1; j < kControls; ++j) {
            const Circle &a = layout.controls[i];
            const Circle &b = layout.controls[j];
            apart = apart && std::hypot(a.centre.x - b.centre.x, a.centre.y - b.centre.y) >= a.radius + b.radius;
        }
    check(apart, "no two controls overlap");
    const Circle &d = layout.dpad;
    check(d.centre.x - d.radius >= insets.left - 0.5f && d.centre.y - d.radius >= insets.top - 0.5f &&
              d.centre.y + d.radius <= height - insets.bottom + 0.5f && d.centre.x + d.radius < layout.stick_split,
          "the D-pad is on the left, on screen");
    bool dpad_apart = true;
    for (const Circle &c : layout.controls)
        dpad_apart = dpad_apart && std::hypot(c.centre.x - d.centre.x, c.centre.y - d.centre.y) >= c.radius + d.radius;
    check(dpad_apart, "the D-pad overlaps no button");
    check(at(layout, Control::Cross).centre.x > layout.stick_split, "the face buttons are on the right");
    check(at(layout, Control::L).centre.x < layout.stick_split, "L is on the left");
    check(at(layout, Control::L).centre.y < height * 0.3f && at(layout, Control::R).centre.y < height * 0.3f,
          "the shoulders are at the top");
    check(at(layout, Control::Triangle).centre.y < at(layout, Control::Cross).centre.y &&
              at(layout, Control::Square).centre.x < at(layout, Control::Circle).centre.x,
          "the face buttons make the PSP's diamond");
}

void test_layouts() {
    test_layout_fits(1280.0f, 576.0f, {}, 1.0f, "20:9 fits");
    test_layout_fits(1920.0f, 1080.0f, {}, 1.0f, "16:9 fits");
    test_layout_fits(2400.0f, 1080.0f, {128.0f, 0.0f, 0.0f, 0.0f}, 1.0f, "a cutout on the left is kept clear");
    test_layout_fits(2400.0f, 1080.0f, {0.0f, 0.0f, 128.0f, 0.0f}, 1.5f, "larger controls still fit");
    test_layout_fits(1280.0f, 800.0f, {}, 0.6f, "16:10 at a small size fits");
}

// A game played on the arrows: the two pads mirrored, the shoulders above them.
void test_low_pad() {
    for (const auto &[width, height, insets, size] :
         {std::tuple{2400.0f, 1080.0f, Insets{}, 1.0f}, std::tuple{2400.0f, 1080.0f, Insets{128.0f, 0.0f, 0.0f, 0.0f}, 1.0f},
          std::tuple{2400.0f, 1080.0f, Insets{0.0f, 0.0f, 128.0f, 0.0f}, 1.6f},
          std::tuple{1280.0f, 800.0f, Insets{}, 0.6f}}) {
        const Layout layout = make_layout(width, height, insets, size, true, Arrangement::LowPad);
        const Circle &up = at(layout, Control::Triangle), &down = at(layout, Control::Cross);
        const Circle &l = at(layout, Control::L), &r = at(layout, Control::R);
        const Point diamond{up.centre.x, (up.centre.y + down.centre.y) * 0.5f};
        check(std::fabs(layout.dpad.centre.y - diamond.y) < 0.5f, "the D-pad is level with the face buttons");
        check(std::fabs(layout.dpad.centre.x - (width - diamond.x)) < 0.5f, "and mirrors them");
        check(l.centre.y == r.centre.y && l.centre.x == layout.dpad.centre.x && r.centre.x == diamond.x,
              "L and R sit above the two");
        const float gap = up.centre.y - up.radius - (r.centre.y + r.radius);
        check(gap >= 0.0f && gap < up.radius, "close, without touching");
        for (const Circle *c : {&l, &r, &down, &at(layout, Control::Circle)})
            check(c->centre.x + c->radius <= width - insets.right && c->centre.x - c->radius >= insets.left &&
                      c->centre.y - c->radius >= insets.top && c->centre.y + c->radius <= height,
                  "all on screen");
        const Circle &start = at(layout, Control::Start);
        check(std::hypot(start.centre.x - r.centre.x, start.centre.y - r.centre.y) >= start.radius + r.radius,
              "R is clear of Start");
    }
}

void test_stick_maths() {
    check(stick_deflection({0.0f, 0.0f}, 100.0f).x == 0.0f, "no push at the centre");
    check(stick_deflection({10.0f, 0.0f}, 100.0f).x == 0.0f, "a twitch inside the dead zone is nothing");
    const Point full = stick_deflection({200.0f, 0.0f}, 100.0f);
    check(std::fabs(full.x - 1.0f) < 1e-5f && full.y == 0.0f, "beyond the reach is full deflection");
    const Point half = stick_deflection({0.0f, -56.0f}, 100.0f);
    check(half.y < -0.45f && half.y > -0.55f, "half way is about half");
    const Point diagonal = stick_deflection({100.0f, 100.0f}, 100.0f);
    check(std::fabs(std::hypot(diagonal.x, diagonal.y) - 1.0f) < 1e-4f, "a diagonal is not more than full");
}

void test_dpad() {
    const float r = 100.0f;
    check(dpad_buttons({0.0f, -80.0f}, r) == 0x10u, "up");
    check(dpad_buttons({80.0f, 0.0f}, r) == 0x20u, "right");
    check(dpad_buttons({0.0f, 80.0f}, r) == 0x40u, "down");
    check(dpad_buttons({-80.0f, 0.0f}, r) == 0x80u, "left");
    check(dpad_buttons({60.0f, -60.0f}, r) == 0x30u, "up and right together");
    check(dpad_buttons({-60.0f, 60.0f}, r) == 0xC0u, "down and left together");
    check(dpad_buttons({80.0f, -20.0f}, r) == 0x20u, "a little off right is still right alone");
    check(dpad_buttons({5.0f, 5.0f}, r) == 0u, "the middle presses nothing");

    Controls controls;
    const Layout layout = make_layout(1280.0f, 576.0f, {}, 1.0f);
    controls.set_layout(layout);
    const Point centre = layout.dpad.centre;
    controls.finger_down(1, {centre.x, centre.y - layout.dpad.radius * 0.7f});
    check(controls.buttons() == 0x10u, "a finger on the D-pad's top arm presses up");
    controls.finger_move(1, {centre.x + layout.dpad.radius * 0.7f, centre.y});
    check(controls.buttons() == 0x20u, "sliding to the right arm presses right without lifting");
    // Owned until lifted: a D-pad finger dragged far away stays the D-pad's,
    // never the stick's or the camera's.
    controls.finger_move(1, {centre.x + 600.0f, centre.y});
    check(controls.buttons() == 0x20u && !controls.stick_state().active, "a D-pad finger stays the D-pad's");
    check(controls.take_camera_drag().x == 0.0f, "and never turns the camera");
    controls.finger_up(1);
    check(controls.buttons() == 0u, "lifting it lets go");

    const Layout hidden = make_layout(1280.0f, 576.0f, {}, 1.0f, false);
    controls.set_layout(hidden);
    controls.finger_down(2, centre);
    check(controls.buttons() == 0u && controls.stick_state().active, "without the D-pad its place is the stick's");
}

void test_fingers() {
    Controls controls;
    const Layout layout = make_layout(1280.0f, 576.0f, {}, 1.0f);
    controls.set_layout(layout);

    // A thumb on the left moves; one on Cross presses; one on the free right
    // half turns the camera; all at once.
    controls.finger_down(1, {200.0f, 400.0f});
    controls.finger_move(1, {200.0f + layout.stick_radius, 400.0f});
    controls.finger_down(2, at(layout, Control::Cross).centre);
    controls.finger_down(3, {800.0f, 250.0f});
    controls.finger_move(3, {830.0f, 240.0f});
    check(std::fabs(controls.stick().x - 1.0f) < 1e-4f, "the stick pushes right");
    check(controls.buttons() == 0x4000u, "Cross is held");
    const Point drag = controls.take_camera_drag();
    check(drag.x == 30.0f && drag.y == -10.0f, "the camera drag is what the finger moved");
    check(controls.take_camera_drag().x == 0.0f, "a drag is taken once");

    // Sliding from Cross to Circle moves the press; off the buttons, nothing.
    controls.finger_move(2, at(layout, Control::Circle).centre);
    check(controls.buttons() == 0x2000u, "sliding onto Circle presses it instead");
    controls.finger_move(2, {640.0f, 300.0f});
    check(controls.buttons() == 0u, "sliding off the buttons lets go");

    // The stick follows a thumb dragged past its reach.
    controls.finger_move(1, {200.0f + layout.stick_radius * 3.0f, 400.0f});
    controls.finger_move(1, {200.0f + layout.stick_radius * 1.5f, 400.0f});
    check(controls.stick().x < 0.0f, "coming back from a long drag pushes the other way at once");

    controls.finger_up(1);
    check(controls.stick().x == 0.0f && !controls.stick_state().active, "lifting the thumb centres the stick");
    controls.finger_down(4, at(layout, Control::Menu).centre);
    check(controls.take_menu() && !controls.take_menu(), "the menu button is one tap");
    check(controls.buttons() == 0u, "the menu button presses no PSP button");
    controls.release_all();
    check(!controls.any_finger() && controls.buttons() == 0u, "release_all lets go of everything");
}

} // namespace

// The game touched directly: a song's lanes and a menu.
void test_direct() {
    bool playing = true;
    DirectTouch touch;
    touch.set_rules({[&] { return playing; }, [](float x, float) { return x < 100.0f ? 0x80u : 0x10u; },
                     [](float x, float, std::uint32_t &press) { press = 0x2000u; return x < 100.0f; }});
    touch.finger_down(1, {50.0f, 0.0f});
    touch.finger_up(1);
    check(touch.sample() == 0x80u && touch.sample() == 0u, "a tap between two samples counts once");
    touch.finger_down(1, {50.0f, 0.0f});
    touch.finger_down(2, {150.0f, 0.0f});
    check(touch.sample() == 0x90u, "two fingers play a chord");
    touch.finger_move(1, {150.0f, 0.0f});
    touch.finger_up(2);
    check(touch.sample() == 0x80u, "a held note stays when the finger drifts");
    touch.finger_down(3, {60.0f, 0.0f});
    check(touch.sample() == 0u && touch.sample() == 0x80u, "another finger on the same lane is a new press");
    touch.finger_up(1);
    touch.finger_down(4, {60.0f, 0.0f});
    touch.finger_up(4);
    touch.finger_up(3);
    check(touch.sample() == 0u && touch.sample() == 0x80u && touch.sample() == 0u, "also when both lifted at once");

    playing = false;
    touch.finger_down(1, {50.0f, 50.0f});
    check(touch.sample() == 0u, "a menu waits for the tap to end");
    touch.finger_up(1);
    int held = 0;
    for (int i = 0; i < 10; ++i) held += touch.sample() == 0x2000u ? 1 : 0;
    check(held == 3 && !touch.take_click(), "a button's tap presses it for a moment");
    touch.finger_down(1, {150.0f, 50.0f});
    touch.finger_up(1);
    check(touch.take_click().has_value() && !touch.take_click(), "a line's tap is a click, once");
    touch.finger_down(1, {150.0f, 150.0f});
    touch.finger_move(1, {152.0f, 110.0f});
    touch.finger_up(1);
    int down = 0;
    bool last = false;
    for (int i = 0; i < 30; ++i) {
        const bool now = touch.sample() == 0x40u;
        down += now && !last ? 1 : 0;
        last = now;
    }
    check(down == 2 && !touch.take_click(), "a drag up goes two lines down and clicks nothing");
}

int main() {
    test_direct();
    test_layouts();
    test_low_pad();
    test_stick_maths();
    test_dpad();
    test_fingers();
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "touch controls tests passed\n";
    return 0;
}
