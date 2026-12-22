// Copyright Contributors to the Open Shading Language project.
// SPDX-License-Identifier: BSD-3-Clause
// https://github.com/AcademySoftwareFoundation/OpenShadingLanguage

#pragma once

#include <OSL/testrender.h>

#include <string>

OSL_NAMESPACE_BEGIN

/// Read all triangle primitives of a binary glTF (.glb) file into one mesh,
/// centered on the origin and scaled to fit a unit radius sphere. This is a
/// minimal reader for preview geometry: it requires float attributes held in
/// the file itself, and nodes without transforms.
bool
load_glb_mesh(const std::string& filename, TestRenderMesh& mesh,
              std::string& error);

OSL_NAMESPACE_END
