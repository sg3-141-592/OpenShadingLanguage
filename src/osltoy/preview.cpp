// Copyright Contributors to the Open Shading Language project.
// SPDX-License-Identifier: BSD-3-Clause
// https://github.com/AcademySoftwareFoundation/OpenShadingLanguage

#include "preview.h"
#include "glbmesh.h"

#include <OpenImageIO/filesystem.h>
#include <OpenImageIO/imagebuf.h>
#include <OpenImageIO/strutil.h>

#include <algorithm>
#include <cmath>

OSL_NAMESPACE_BEGIN

namespace {

constexpr int max_samples = 64;
constexpr float pi        = 3.14159265358979f;



// A unit sphere facing the camera down -z, with u increasing to the right and
// v increasing downward at the front, matching the orientation of the 2D view.
TestRenderMesh
make_sphere(int usteps = 64, int vsteps = 32)
{
    TestRenderMesh mesh;
    for (int j = 0; j <= vsteps; ++j) {
        float v     = float(j) / vsteps;
        float theta = pi * v;
        for (int i = 0; i <= usteps; ++i) {
            float u    = float(i) / usteps;
            float phi  = 2 * pi * u;
            float p[3] = { -std::sin(phi) * std::sin(theta), std::cos(theta),
                           -std::cos(phi) * std::sin(theta) };
            mesh.positions.insert(mesh.positions.end(), p, p + 3);
            mesh.normals.insert(mesh.normals.end(), p, p + 3);
            mesh.texcoords.push_back(u);
            mesh.texcoords.push_back(v);
        }
    }
    for (int j = 0; j < vsteps; ++j) {
        for (int i = 0; i < usteps; ++i) {
            int a = j * (usteps + 1) + i;
            int b = a + usteps + 1;
            int c = a + 1;
            int d = b + 1;
            // Skip the triangles which collapse to a point at the poles.
            if (j != 0)
                mesh.triangles.insert(mesh.triangles.end(), { a, b, c });
            if (j != vsteps - 1)
                mesh.triangles.insert(mesh.triangles.end(), { c, b, d });
        }
    }
    return mesh;
}



// Write a latitude-longitude environment: a dim sky and ground with one broad
// light, so that the shape of the sphere and any reflections can be seen.
bool
write_environment(const std::string& filename)
{
    const int width = 256, height = 128;
    OIIO::ImageBuf env(OIIO::ImageSpec(width, height, 3, OIIO::TypeFloat));
    for (int y = 0; y < height; ++y) {
        float theta = pi * (y + 0.5f) / height;
        for (int x = 0; x < width; ++x) {
            float phi = 2 * pi * (x + 0.5f) / width;
            Vec3 dir(std::sin(theta) * std::sin(phi), std::cos(theta),
                     std::sin(theta) * std::cos(phi));
            float sky   = 0.1f + 0.3f * std::max(0.0f, dir.y);
            float key   = std::max(0.0f, dir.dot(Vec3(-1, 1, 1).normalized()));
            float light = sky + 6.0f * std::pow(key, 8.0f);
            float pixel[3] = { light, light, light };
            env.setpixel(x, y, pixel);
        }
    }
    return env.write(filename);
}

}  // namespace



OSLToyPreview::OSLToyPreview(int xres, int yres, const std::string& mesh_file,
                             const std::string& env_file)
    : m_xres(xres), m_yres(yres), m_envmap(env_file)
{
    std::string error;
    if (!mesh_file.empty() && !load_glb_mesh(mesh_file, m_mesh, error))
        OIIO::Strutil::print(stderr, "osltoy: {}, using a sphere\n", error);
    if (m_mesh.triangles.empty())
        m_mesh = make_sphere();

    if (m_envmap.empty()) {
        m_envmap = OIIO::Filesystem::temp_directory_path() + "/"
                   + OIIO::Filesystem::unique_path("osltoy-env-%%%%-%%%%.exr");
        m_owns_envmap = write_environment(m_envmap);
        // Without the file the session falls back to a uniform background.
        if (!m_owns_envmap)
            m_envmap.clear();
    }
    m_thread = std::thread([this]() { run(); });
}



OSLToyPreview::~OSLToyPreview()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
    }
    interrupt();
    m_wake.notify_one();
    m_thread.join();
    m_session.reset();
    if (m_owns_envmap)
        OIIO::Filesystem::remove(m_envmap);
}



void
OSLToyPreview::set_material(Material material)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pending     = std::move(material);
        m_has_pending = true;
    }
    interrupt();
    m_wake.notify_one();
}



void
OSLToyPreview::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_has_pending = false;
        m_rendering   = false;
        m_frame.clear();
        m_error.clear();
    }
    interrupt();
}



bool
OSLToyPreview::poll(std::vector<float>& rgb, int& width, int& height,
                    int& samples, std::string& error)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_frame.empty() && m_error.empty())
        return false;
    rgb     = std::move(m_frame);
    width   = m_width;
    height  = m_height;
    samples = m_samples;
    error   = std::move(m_error);
    m_frame.clear();
    m_error.clear();
    return true;
}



void
OSLToyPreview::interrupt()
{
    std::lock_guard<std::mutex> lock(m_session_mutex);
    if (m_session)
        m_session->cancel();
}



bool
OSLToyPreview::create_session(const std::vector<std::string>& include_paths,
                              std::string& error)
{
    TestRenderSettings settings;
    settings.includePaths = include_paths;
    auto session          = std::make_unique<TestRenderSession>();
    TestRenderCamera camera;
    camera.eye[1] = 0.5f;  // look slightly down
    camera.eye[2] = 2.8f;
    camera.width  = m_xres;
    camera.height = m_yres;
    if (!session->initialize(settings, error)
        || !session->setScene(m_mesh, error)
        || !session->setCamera(camera, error)
        || !session->setEnvironmentMap(m_envmap, error))
        return false;

    std::lock_guard<std::mutex> lock(m_session_mutex);
    m_session       = std::move(session);
    m_include_paths = include_paths;
    return true;
}



bool
OSLToyPreview::apply(const Material& material, std::string& error)
{
    // Include paths are fixed when a session is initialized.
    if ((!m_session || material.include_paths != m_include_paths)
        && !create_session(material.include_paths, error))
        return false;
    return m_session->setMaterialFromOsl(material.source, material.name,
                                         material.output, material.params,
                                         error)
           && m_session->prepare(error);
}



void
OSLToyPreview::run()
{
    std::unique_lock<std::mutex> lock(m_mutex);
    while (true) {
        m_wake.wait(lock, [this]() {
            return m_quit || m_has_pending || m_rendering;
        });
        if (m_quit)
            break;

        std::string error;
        bool ok = true;
        if (m_has_pending) {
            Material material = std::move(m_pending);
            m_has_pending     = false;
            m_rendering       = false;
            m_frame.clear();
            m_error.clear();
            lock.unlock();
            ok = apply(material, error);
            lock.lock();
            m_rendering = ok;
        }

        if (ok && !m_has_pending && m_rendering && !m_quit) {
            lock.unlock();
            std::vector<float> rgb;
            int width = 0, height = 0;
            const int before = m_session->samplesDone();
            ok               = m_session->renderSamples(1, error);
            const int done   = m_session->samplesDone();
            if (ok && done > before)
                m_session->copyFrame(rgb, width, height);
            lock.lock();
            // Drop the result if it was superseded while rendering.
            if (!m_has_pending && m_rendering) {
                if (!rgb.empty()) {
                    m_frame   = std::move(rgb);
                    m_width   = width;
                    m_height  = height;
                    m_samples = done;
                }
                m_rendering = ok && done < max_samples;
            }
        }

        if (!ok && !m_has_pending) {
            m_error     = error;
            m_rendering = false;
        }
    }
}

OSL_NAMESPACE_END
