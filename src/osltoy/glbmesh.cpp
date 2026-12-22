// Copyright Contributors to the Open Shading Language project.
// SPDX-License-Identifier: BSD-3-Clause
// https://github.com/AcademySoftwareFoundation/OpenShadingLanguage

#include "glbmesh.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

OSL_NAMESPACE_BEGIN

namespace {

constexpr int GL_UNSIGNED_BYTE_TYPE  = 5121;
constexpr int GL_UNSIGNED_SHORT_TYPE = 5123;
constexpr int GL_UNSIGNED_INT_TYPE   = 5125;
constexpr int GL_FLOAT_TYPE          = 5126;



// The elements of an accessor, checked to lie within the binary chunk.
struct Elements {
    const char* data = nullptr;
    qint64 count     = 0;
    qint64 stride    = 0;
    int type         = 0;
};



bool
get_elements(const QJsonObject& gltf, const QByteArray& bin, int index,
             const char* shape, int ncomponents, Elements& result)
{
    QJsonObject accessor = gltf["accessors"].toArray().at(index).toObject();
    QJsonObject view     = gltf["bufferViews"]
                           .toArray()
                           .at(accessor["bufferView"].toInt(-1))
                           .toObject();
    if (view.isEmpty() || view["buffer"].toInt() != 0
        || accessor.contains("sparse") || accessor["type"].toString() != shape)
        return false;

    result.type   = accessor["componentType"].toInt();
    int size      = result.type == GL_UNSIGNED_BYTE_TYPE    ? 1
                    : result.type == GL_UNSIGNED_SHORT_TYPE ? 2
                                                            : 4;
    result.count  = qint64(accessor["count"].toDouble());
    result.stride = view["byteStride"].toInt(size * ncomponents);
    qint64 offset = qint64(view["byteOffset"].toDouble())
                    + qint64(accessor["byteOffset"].toDouble());
    if (offset < 0 || result.count <= 0 || result.stride < size * ncomponents
        || result.count > bin.size()
        || offset + (result.count - 1) * result.stride + size * ncomponents
               > bin.size())
        return false;
    result.data = bin.constData() + offset;
    return true;
}



bool
append_floats(const QJsonObject& gltf, const QByteArray& bin, int index,
              const char* shape, int ncomponents, std::vector<float>& values)
{
    Elements e;
    if (!get_elements(gltf, bin, index, shape, ncomponents, e)
        || e.type != GL_FLOAT_TYPE)
        return false;
    for (qint64 i = 0; i < e.count; ++i)
        for (int c = 0; c < ncomponents; ++c)
            values.push_back(
                qFromLittleEndian<float>(e.data + i * e.stride + 4 * c));
    return true;
}



void
fit_to_unit_sphere(std::vector<float>& positions)
{
    float lo[3], hi[3];
    for (int c = 0; c < 3; ++c) {
        lo[c] = std::numeric_limits<float>::max();
        hi[c] = std::numeric_limits<float>::lowest();
    }
    for (size_t i = 0; i < positions.size(); ++i) {
        lo[i % 3] = std::min(lo[i % 3], positions[i]);
        hi[i % 3] = std::max(hi[i % 3], positions[i]);
    }
    float radius = 0;
    for (size_t i = 0; i < positions.size(); i += 3) {
        float d2 = 0;
        for (int c = 0; c < 3; ++c) {
            positions[i + c] -= 0.5f * (lo[c] + hi[c]);
            d2 += positions[i + c] * positions[i + c];
        }
        radius = std::max(radius, std::sqrt(d2));
    }
    if (radius > 0)
        for (float& p : positions)
            p /= radius;
}

}  // namespace



bool
load_glb_mesh(const std::string& filename, TestRenderMesh& mesh,
              std::string& error)
{
    QFile file(QString::fromStdString(filename));
    if (!file.open(QIODevice::ReadOnly)) {
        error = "could not open " + filename;
        return false;
    }
    const QByteArray data = file.readAll();

    // A 12 byte header, then a JSON chunk and a binary chunk, each preceded
    // by its length and type.
    auto word = [&](qint64 offset) {
        return qFromLittleEndian<quint32>(data.constData() + offset);
    };
    error = filename + " is not a supported GLB file";
    if (data.size() < 20 || word(0) != 0x46546C67 || word(16) != 0x4E4F534A)
        return false;
    const qint64 json_size = word(12);
    const qint64 bin_start = 20 + json_size + 8;
    if (bin_start > data.size() || word(bin_start - 4) != 0x004E4942
        || bin_start + word(bin_start - 8) > data.size())
        return false;
    const QJsonObject gltf
        = QJsonDocument::fromJson(data.mid(20, json_size)).object();
    const QByteArray bin = data.mid(bin_start, word(bin_start - 8));

    for (const auto& node : gltf["nodes"].toArray()) {
        const QJsonObject n = node.toObject();
        if (n.contains("matrix") || n.contains("translation")
            || n.contains("rotation") || n.contains("scale")) {
            error = filename + " has node transforms, which are not supported";
            return false;
        }
    }

    TestRenderMesh result;
    for (const auto& m : gltf["meshes"].toArray()) {
        for (const auto& p : m.toObject()["primitives"].toArray()) {
            const QJsonObject primitive = p.toObject();
            if (primitive["mode"].toInt(4) != 4)  // triangles
                continue;
            const QJsonObject attributes = primitive["attributes"].toObject();
            const int first              = int(result.positions.size() / 3);
            const bool attributes_ok
                = append_floats(gltf, bin, attributes["POSITION"].toInt(-1),
                                "VEC3", 3, result.positions)
                  && append_floats(gltf, bin, attributes["NORMAL"].toInt(-1),
                                   "VEC3", 3, result.normals)
                  && append_floats(gltf, bin,
                                   attributes["TEXCOORD_0"].toInt(-1), "VEC2",
                                   2, result.texcoords);
            const int count = int(result.positions.size() / 3) - first;
            Elements indices;
            if (!attributes_ok
                || result.normals.size() != result.positions.size()
                || result.texcoords.size() / 2 != result.positions.size() / 3
                || !get_elements(gltf, bin, primitive["indices"].toInt(-1),
                                 "SCALAR", 1, indices)
                || indices.count % 3 != 0)
                return false;
            for (qint64 i = 0; i < indices.count; ++i) {
                const char* src = indices.data + i * indices.stride;
                quint32 v;
                if (indices.type == GL_UNSIGNED_INT_TYPE)
                    v = qFromLittleEndian<quint32>(src);
                else if (indices.type == GL_UNSIGNED_SHORT_TYPE)
                    v = qFromLittleEndian<quint16>(src);
                else if (indices.type == GL_UNSIGNED_BYTE_TYPE)
                    v = quint8(*src);
                else
                    return false;
                if (v >= quint32(count))
                    return false;
                result.triangles.push_back(first + int(v));
            }
        }
    }
    if (result.triangles.empty())
        return false;

    fit_to_unit_sphere(result.positions);
    mesh = std::move(result);
    error.clear();
    return true;
}

OSL_NAMESPACE_END
