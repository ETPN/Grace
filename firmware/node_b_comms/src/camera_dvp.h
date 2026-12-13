#pragma once

#include <esp_camera.h>

bool camera_dvp_init();
bool camera_is_ready();
bool camera_capture_jpeg(camera_fb_t** out_fb);
void camera_release_fb(camera_fb_t* fb);
