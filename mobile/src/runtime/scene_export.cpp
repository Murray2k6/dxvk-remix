#include "scene_export.h"

#include "background.h"

#include <cstring>

namespace rpm {
namespace {

constexpr size_t kMostWaiting = 64u << 20;                              // bytes that wait for the storage
constexpr size_t kMostReads = 24u << 20;                                // bytes that are on their way from the GPU
constexpr size_t kCopyPerFrame = 2u << 20;                              // bytes that the game's thread copies itself

void addPart(usd::Capture::Shape& shape, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices, const SurfaceRange& r) {
  usd::Mesh part;
  part.vertices.reserve(r.vertexCount);
  for (uint32_t v = r.firstVertex; v < r.firstVertex + r.vertexCount; ++v) {
    const Vertex& x = vertices[v];
    usd::Vertex o{};
    std::memcpy(o.position, x.pos, 12);
    for (int k = 0; k < 3; ++k) {
      o.normal[k] = float(int8_t(x.normal >> (8 * k))) / 127;
    }
    o.uv[0] = x.uv[0];
    o.uv[1] = x.uv[1];
    o.color = x.color;
    part.vertices.push_back(o);
  }
  part.indices.assign(indices.begin() + r.firstIndex, indices.begin() + r.firstIndex + r.indexCount);
  shape.parts.push_back(std::move(part));
}

} // namespace

SceneExport::SceneExport(Renderer& renderer, std::shared_ptr<usd::Capture> capture, std::string folder) : m_renderer(renderer), m_capture(std::move(capture)), m_folder(std::move(folder)) {}

SceneExport::~SceneExport() {
  {
    std::lock_guard<std::mutex> l(m_lock);
    m_stop = true;
  }
  m_wake.notify_all();
  if (m_thread.joinable()) {
    m_thread.join();
  }
  for (auto& [name, mesh] : m_meshes) {
    m_renderer.unpin(mesh);
  }
  for (Item& i : m_items) {
    if (i.mesh) {
      m_renderer.unpin(i.mesh);
    }
  }
  for (Mesh* mesh : m_written) {
    m_renderer.unpin(mesh);
  }
  for (Read& r : m_textures) {
    if (r.read) {
      m_renderer.endRead(*r.read);
    }
    m_renderer.unpin(r.texture);
  }
}

void SceneExport::addMesh(uint64_t name, Mesh* mesh) {
  m_renderer.pin(mesh);
  m_meshes.push_back({ name, mesh });
  ++m_total;
}

void SceneExport::addTexture(uint64_t name, Texture* texture) {
  m_renderer.pin(texture);
  m_textures.push_back({ name, texture, nullptr });
  ++m_total;
}

void SceneExport::push(Item&& item) {
  {
    std::lock_guard<std::mutex> l(m_lock);
    m_bytes += item.bytes;
    m_items.push_back(std::move(item));
  }
  m_wake.notify_all();
}

bool SceneExport::step() {
  if (!m_thread.joinable()) {
    m_thread = std::thread([this] { write(); });
  }
  std::vector<Mesh*> written;
  size_t waiting;
  {
    std::lock_guard<std::mutex> l(m_lock);
    if (m_ended) {
      return true;
    }
    written.swap(m_written);
    waiting = m_bytes;
  }
  for (Mesh* mesh : written) {
    m_renderer.unpin(mesh);
  }

  // The writer reads the geometry of ray tracing hardware by itself. The one buffer that holds the scene without it can move, so that is copied here.
  size_t copied = 0;
  while (!m_meshes.empty() && waiting < kMostWaiting && copied < kCopyPerFrame) {
    auto [name, mesh] = m_meshes.front();
    m_meshes.pop_front();
    Item i;
    i.name = name;
    if (m_renderer.hardware()) {
      i.mesh = mesh;
      i.bytes = size_t(mesh->geometry.size);
    } else {
      m_renderer.readMesh(*mesh, i.vertices, i.indices);
      i.surfaces = mesh->surfaces;
      i.bytes = i.vertices.size() * sizeof(Vertex) + i.indices.size() * 4;
      copied += i.bytes;
      m_renderer.unpin(mesh);
    }
    waiting += i.bytes;
    push(std::move(i));
  }

  size_t onTheWay = 0;
  for (auto r = m_textures.begin(); r != m_textures.end();) {
    if (waiting >= kMostWaiting || onTheWay >= kMostReads || copied >= kCopyPerFrame * 4) {
      break;
    }
    const size_t bytes = size_t(r->texture->width) * r->texture->height * 4;
    if (!r->read) {
      r->read = m_renderer.readLater(r->texture);
    }
    if (!m_renderer.endOfRead(*r->read)) {
      onTheWay += bytes;
      ++r;
      continue;
    }
    Item i;
    i.name = r->name;
    i.bytes = bytes;
    m_renderer.takeRead(*r->read, i.picture.width, i.picture.height, i.picture.rgba);
    m_renderer.endRead(*r->read);
    m_renderer.unpin(r->texture);
    copied += bytes;
    waiting += bytes;
    push(std::move(i));
    r = m_textures.erase(r);
  }

  if (m_meshes.empty() && m_textures.empty()) {
    {
      std::lock_guard<std::mutex> l(m_lock);
      m_all = true;
    }
    m_wake.notify_all();
  }
  return false;
}

void SceneExport::write() {
  runInBackground();
  std::string error;
  bool ok = usd::prepareCapture(m_folder, error);
  std::unique_lock<std::mutex> l(m_lock);
  while (ok && !m_stop) {
    if (m_items.empty()) {
      if (m_all) {
        break;
      }
      m_wake.wait(l);
      continue;
    }
    Item i = std::move(m_items.front());
    m_items.pop_front();
    l.unlock();
    if (!i.picture.rgba.empty()) {
      ok = usd::writeCaptureTexture(m_folder, i.name, i.picture, error);
    } else if (i.mesh || !i.vertices.empty()) {
      if (i.mesh) {
        i.surfaces = i.mesh->surfaces;
        m_renderer.readMesh(*i.mesh, i.vertices, i.indices);
      }
      auto shape = m_capture->meshes.find(i.name);
      for (const SurfaceRange& r : i.surfaces) {
        if (shape != m_capture->meshes.end() && size_t(r.firstVertex) + r.vertexCount <= i.vertices.size() && size_t(r.firstIndex) + r.indexCount <= i.indices.size()) {
          addPart(shape->second, i.vertices, i.indices, r);
        }
      }
      if (shape != m_capture->meshes.end()) {
        ok = usd::writeCaptureMesh(m_folder, i.name, shape->second, *m_capture, error);
        shape->second.parts = {};
      }
    } else {                                                            // a picture that could not be read
      for (auto& [name, look] : m_capture->looks) {
        if (look.texture == i.name) {
          look.texture = 0;
        }
      }
    }
    ++m_done;
    l.lock();
    m_bytes -= i.bytes;
    if (i.mesh) {
      m_written.push_back(i.mesh);
    }
  }
  const bool whole = ok && !m_stop;
  l.unlock();
  const std::string path = whole ? usd::writeCapture(m_folder, *m_capture, error) : std::string();
  l.lock();
  m_path = path;
  m_error = error;
  m_ended = true;
}

} // namespace rpm
