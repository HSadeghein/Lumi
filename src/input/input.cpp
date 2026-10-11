#include "input/input.hpp"

namespace lumi {

void input_begin_frame(input_state& input)
{
    input.quit_requested         = false;
    input.escape_pressed         = false;
    input.reload_shaders_pressed = false;
    input.free_camera_toggled    = false;
    input.pause_toggled          = false;
    input.mouse_delta_x          = 0.0f;
    input.mouse_delta_y          = 0.0f;
}

void input_end_simulation_step(input_state& input)
{
    input.jump_pressed = false;
}

}  // namespace lumi
