#pragma once
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../usd/capture.h"
#include "renderer.h"

namespace rpm {

// Saves a scene as USD while the game goes on. The game's thread only does a small part of the work in each frame, and a thread of its own
// writes one file after the other, so that neither the frames nor the memory suffer from a large scene.
class SceneExport {
public:
  // The capture has everything but the pictures and the geometry.
  SceneExport(Renderer& renderer, std::shared_ptr<usd::Capture> capture, std::string folder);
  ~SceneExport();                                                       // gives up what is not written yet

  void addMesh(uint64_t name, Mesh* mesh);
  void addTexture(uint64_t name, Texture* texture);
  // One small step, once per frame. Returns true when the export has ended.
  bool step();

  uint32_t done() const { return m_done; }
  uint32_t total() const { return m_total; }
  const std::string& path() const { return m_path; }                   // empty when it failed
  const std::string& error() const { return m_error; }

private:
  struct Item {
    uint64_t name = 0;
    Mesh* mesh = nullptr;                                               // to be read by the writer
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<SurfaceRange> surfaces;
    usd::Image picture;
    size_t bytes = 0;
  };
  struct Read { uint64_t name; Texture* texture; std::shared_ptr<TextureRead> read; };
  void write();
  void push(Item&& item);

  Renderer& m_renderer;
  std::shared_ptr<usd::Capture> m_capture;
  std::string m_folder;
  std::deque<std::pair<uint64_t, Mesh*>> m_meshes;
  std::deque<Read> m_textures;

  std::mutex m_lock;
  std::condition_variable m_wake;
  std::deque<Item> m_items;                                             // for the writer
  std::vector<Mesh*> m_written;                                         // the writer needs these no more
  size_t m_bytes = 0;                                                   // of the items
  bool m_all = false, m_stop = false, m_ended = false;
  std::atomic<uint32_t> m_done{ 0 };
  uint32_t m_total = 0;
  std::string m_path, m_error;
  std::thread m_thread;
};

} // namespace rpm
