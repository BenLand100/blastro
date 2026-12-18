/*
 * BLastro - Astronomical Image Processing Software
 * Copyright (C) 2026 Benjamin Land
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

// Minimal binary-compatible C ABI declarations for the legacy PCL plugin bridge.
// Replaces the external thirdparty/PCL header dependency.

#include <cstddef>
#include <cstdint>

using int8 = std::int8_t;
using uint8 = std::uint8_t;
using int16 = std::int16_t;
using uint16 = std::uint16_t;
using int32 = std::int32_t;
using uint32 = std::uint32_t;
using int64 = std::int64_t;
using uint64 = std::uint64_t;
using char16_type = char16_t;
using size_type = std::size_t;

using api_bool = uint32;
constexpr api_bool api_false = 0u;
constexpr api_bool api_true = 1u;
constexpr uint32 PCL_API_Version = 0x0188u;

#define api_func

// Opaque API handle types
using api_handle = void*;
using const_api_handle = const void*;

using meta_process_handle = const_api_handle;
using meta_parameter_handle = const_api_handle;
using process_handle = api_handle;
using const_process_handle = const_api_handle;
using meta_interface_handle = const_api_handle;
using interface_handle = api_handle;
using const_interface_handle = const_api_handle;
using image_handle = api_handle;
using const_image_handle = const_api_handle;
using view_handle = api_handle;
using const_view_handle = const_api_handle;
using window_handle = api_handle;
using const_window_handle = const_api_handle;
using console_handle = api_handle;
using const_console_handle = const_api_handle;
using timer_handle = api_handle;
using const_timer_handle = const_api_handle;
using thread_handle = api_handle;
using const_thread_handle = const_api_handle;
using control_handle = api_handle;
using const_control_handle = const_api_handle;
using bitmap_handle = api_handle;
using const_bitmap_handle = const_api_handle;
using font_handle = api_handle;
using const_font_handle = const_api_handle;
using cursor_handle = api_handle;
using const_cursor_handle = const_api_handle;
using sizer_handle = api_handle;
using const_sizer_handle = const_api_handle;

using file_enumeration_callback = api_bool (api_func*)(const char16_type*, void*);

// ABI POD structs exchanged with loaded PCL modules
struct api_module_description {
    const char*        uniqueId;
    const char*        versionInfo;
    const char*        name;
    const char16_type* description;
    const char16_type* company;
    const char16_type* author;
    const char16_type* copyright;
    const char16_type* tradeMarks;
    const char16_type* originalFileName;

    struct {
        uint16 year;
        uint8  month;
        uint8  day;
    } releaseDate;

    uint32 apiVersion;
};

struct api_RGBWS {
    float    gamma;
    api_bool isSRGBGamma;
    float    x[3], y[3];
    float    Y[3];
};

struct api_pixtraits_lut {
    static constexpr std::size_t kUint8Count  = 256;
    static constexpr std::size_t kUint16Count = 65536;
    static constexpr std::size_t kUint20Count = 1048576;

    float  pFLUT8  [kUint8Count];
    float  pFLUTA  [kUint8Count];
    float  p1FLUT8 [kUint8Count];
    float  pFLUT16 [kUint16Count];
    float  pFLUT20 [kUint20Count];
    double pDLUT8  [kUint8Count];
    double pDLUTA  [kUint8Count];
    double p1DLUT8 [kUint8Count];
    double pDLUT16 [kUint16Count];
    double pDLUT20 [kUint20Count];
    uint8  p8LUT16 [kUint16Count];
    uint8  p8LUT20 [kUint20Count];
    uint16 p16LUT8 [kUint8Count];
    uint16 p16LUT20[kUint20Count];
    uint32 p20LUT8 [kUint8Count];
    uint32 p20LUT16[kUint16Count];
    uint32 p24LUT8 [kUint8Count];
    uint32 p24LUT16[kUint16Count];
    uint32 p32LUT8 [kUint8Count];
    uint32 p32LUT16[kUint16Count];
    uint32 p32LUT20[kUint20Count];
};

struct api_property_value {
    union {
        api_bool    boolValue;
        int8        int8Value;
        int16       int16Value;
        int32       int32Value;
        int64       int64Value;
        uint8       uint8Value;
        uint16      uint16Value;
        uint32      uint32Value;
        uint64      uint64Value;
        float       floatValue;
        double      doubleValue;
        const void* blockValue;
    } data;

    static_assert(sizeof(data) == sizeof(uint64), "api_property_value::data must be 8 bytes");

    std::size_t dimX;
    std::size_t dimY;
    std::size_t dimZ;
    std::size_t dimT;
    uint64      type;
};

// Callback routine typedefs in namespace pcl
namespace pcl {

using size_type = std::size_t;

using function_resolver = void* (api_func*)(const char*);

// Module callbacks
using module_on_load_routine   = void (api_func*)();
using module_on_unload_routine = void (api_func*)();

// Process callbacks
using process_class_initialization_routine      = void                  (api_func*)(meta_process_handle);
using process_creation_routine                  = process_handle        (api_func*)(meta_process_handle);
using process_destruction_routine               = void                  (api_func*)(process_handle);
using process_clonation_routine                 = process_handle        (api_func*)(const_process_handle);
using process_assignment_routine                = api_bool              (api_func*)(process_handle, const_process_handle);
using process_set_handle_routine                = api_bool              (api_func*)(process_handle, const_api_handle);
using process_initialization_routine            = api_bool              (api_func*)(process_handle);
using process_edit_preferences_routine          = api_bool              (api_func*)(meta_process_handle);
using process_execution_preferences_routine     = uint32                (api_func*)(meta_process_handle);
using process_execution_routine                 = api_bool              (api_func*)(view_handle, process_handle);
using process_global_execution_routine          = api_bool              (api_func*)(process_handle);
using process_default_interface_selection_routine = meta_interface_handle (api_func*)(meta_process_handle);
using process_interface_selection_routine       = meta_interface_handle (api_func*)(const_process_handle);
using process_interface_validation_routine      = api_bool              (api_func*)(const_process_handle, meta_interface_handle);

// Interface callbacks
using interface_control_routine               = void           (api_func*)(interface_handle);
using interface_initialization_routine        = void           (api_func*)(interface_handle, control_handle);
using interface_launch_routine                = api_bool       (api_func*)(interface_handle, meta_process_handle, const_process_handle, api_bool*, uint32*);
using interface_process_instantiation_routine = process_handle (api_func*)(const_interface_handle, meta_process_handle*);
using interface_process_validation_routine    = api_bool       (api_func*)(const_interface_handle, const_process_handle, char16_type*, uint32);
using interface_process_import_routine        = api_bool       (api_func*)(interface_handle, const_process_handle);
using global_notification_routine             = void           (api_func*)(interface_handle);

// Widget, timer, and thread callbacks
using control_event_routine      = api_bool (api_func*)(control_handle, control_handle);
using button_click_event_routine = void     (api_func*)(control_handle, control_handle, api_bool);
using button_check_event_routine = void     (api_func*)(control_handle, control_handle, int32);
using unicode_event_routine      = void     (api_func*)(control_handle, control_handle, const char16_type*);
using event_routine              = void     (api_func*)(control_handle, control_handle);
using value_event_routine        = void     (api_func*)(control_handle, control_handle, int32);
using timer_event_routine        = void     (api_func*)(timer_handle, control_handle);
using thread_exec_routine        = void     (api_func*)(thread_handle);

} // namespace pcl
