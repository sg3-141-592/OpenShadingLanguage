// Copyright Contributors to the Open Shading Language project.
// SPDX-License-Identifier: BSD-3-Clause
// https://github.com/AcademySoftwareFoundation/OpenShadingLanguage

#pragma once

#include <OSL/testrender.h>

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

OSL_NAMESPACE_BEGIN

/// Path traced preview of a shader on a 3D object.  A private thread owns the
/// TestRenderSession and refines the image one sample per pixel at a time, so
/// none of these methods block on rendering.
class OSLToyPreview {
public:
    struct Material {
        std::string source;
        std::string name;
        std::string output;
        OIIO::ParamValueList params;
        std::vector<std::string> include_paths;
    };

    /// Preview a .glb mesh lit by a latitude-longitude environment map. If a
    /// filename is empty (or the mesh can't be read), use a built-in sphere
    /// or environment.
    OSLToyPreview(int xres, int yres, const std::string& mesh_file = "",
                  const std::string& env_file = "");
    ~OSLToyPreview();

    /// Replace the material and restart the render.
    void set_material(Material material);

    /// Move the camera, restarting the render. Distances are in pixels of
    /// mouse movement, and zoom() takes scroll wheel steps. A pass which is
    /// in progress is allowed to finish, so that the image keeps updating
    /// during a continuous drag.
    void orbit(float dx, float dy);
    void pan(float dx, float dy);
    void zoom(float steps);
    void reset_camera();

    /// Stop rendering until the next set_material().
    void stop();

    /// If there is a frame or error that the caller has not yet seen, return
    /// true and fill in the arguments.  `rgb` is empty if there is no new
    /// frame, `error` is empty if there is no new error.
    bool poll(std::vector<float>& rgb, int& width, int& height, int& samples,
              std::string& error);

private:
    void run();
    bool apply(const Material& material, std::string& error);
    bool create_session(const std::vector<std::string>& include_paths,
                        std::string& error);
    void interrupt();
    TestRenderCamera camera() const;  // requires m_mutex
    void camera_changed();

    // The camera circles the target, always upright. Angles are in radians.
    struct Orbit {
        float yaw       = 0.0f;
        float pitch     = 0.175f;  // look slightly down
        float distance  = 2.85f;
        float target[3] = { 0.0f, 0.0f, 0.0f };
    };

    const int m_xres, m_yres;
    std::string m_envmap;
    bool m_owns_envmap = false;  // true for the generated temporary file
    TestRenderMesh m_mesh;

    // Only the render thread uses these, apart from cancel().
    std::unique_ptr<TestRenderSession> m_session;
    std::vector<std::string> m_include_paths;

    // Guards replacement of m_session against cancel() from another thread.
    std::mutex m_session_mutex;

    // Guards everything below.
    std::mutex m_mutex;
    std::condition_variable m_wake;
    Material m_pending;
    bool m_has_pending = false;
    Orbit m_orbit;
    bool m_camera_moved = false;
    bool m_ready        = false;  // the session has a material to render
    bool m_rendering    = false;
    bool m_quit         = false;
    std::vector<float> m_frame;
    int m_width = 0, m_height = 0, m_samples = 0;
    std::string m_error;

    std::thread m_thread;  // last, so it starts after the other members
};

OSL_NAMESPACE_END
