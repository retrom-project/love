/*
 * Copyright (c) 2026 Retrom Project
 * Licensed under the zlib License (see LICENSE).
 *
 * Custom Emscripten WasmFS backends for LÖVE 12.0:
 *   /game -> Read-only lazy 256 KiB Range-backed Content I/O v1 backend (16 MiB LRU)
 *   /save -> Thread-safe writable tracking save backend streaming to host SaveStore
 */

#ifdef __EMSCRIPTEN__

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <emscripten.h>
#include <emscripten/threading.h>
#include <emscripten/wasmfs.h>

#include "backend.h"
#include "file.h"
#include "memory_backend.h"
#include "wasmfs.h"

#include "retrom_host.h"
#include "retrom_wasmfs.h"

namespace {

constexpr uint32_t kBlockBytes = 256 * 1024; /* 256 KiB, aligned with Retrom archiveFetchPolicy */
constexpr size_t kMaxCacheBlocks = 64;       /* 16 MiB bounded worker block LRU */

struct alignas(16) RetromContentIpc {
	alignas(4) std::atomic<int32_t> state; /* 0=idle, 1=pending, 2=ok, -1=error, -2=shutdown */
	alignas(4) int32_t file_id;
	alignas(4) uint32_t offset_lo;
	alignas(4) uint32_t offset_hi;
	alignas(4) uint32_t length;
	alignas(4) int32_t bytes_read;
	alignas(16) uint8_t data[kBlockBytes];
};

RetromContentIpc g_ipc{};

struct ContentFileSpec {
	int32_t id;
	std::string rel_path;
	uint64_t size_bytes;
};

struct SeedSaveSpec {
	std::string rel_path;
	std::vector<uint8_t> bytes;
};

std::vector<ContentFileSpec> g_content_files;
std::unordered_map<uint64_t, std::vector<int32_t>> g_content_by_size;
std::unique_ptr<std::atomic<uint8_t>[]> g_content_was_read;
size_t g_content_read_count = 0;
std::vector<SeedSaveSpec> g_seed_saves;
std::atomic<bool> g_seeding_saves{false};

std::string ascii_lower(const std::string &input) {
	std::string out = input;
	for (char &ch : out) {
		unsigned char c = static_cast<unsigned char>(ch);
		if (c >= 'A' && c <= 'Z') {
			ch = static_cast<char>(c - 'A' + 'a');
		}
	}
	return out;
}

std::string normalize_rel_path(const std::string &input) {
	std::string out;
	out.reserve(input.size());
	for (char ch : input) {
		out.push_back(ch == '\\' ? '/' : ch);
	}
	size_t start = 0;
	while (start < out.size() && out[start] == '/') {
		start++;
	}
	size_t end = out.size();
	while (end > start && out[end - 1] == '/') {
		end--;
	}
	return out.substr(start, end - start);
}

std::vector<std::string> split_path(const std::string &rel) {
	std::vector<std::string> parts;
	size_t pos = 0;
	while (pos < rel.size()) {
		size_t slash = rel.find('/', pos);
		if (slash == std::string::npos) {
			if (pos < rel.size()) {
				parts.push_back(rel.substr(pos));
			}
			break;
		}
		if (slash > pos) {
			parts.push_back(rel.substr(pos, slash - pos));
		}
		pos = slash + 1;
	}
	return parts;
}

struct BlockKey {
	int32_t file_id;
	uint64_t block_index;
	bool operator==(const BlockKey &other) const {
		return file_id == other.file_id && block_index == other.block_index;
	}
};

struct BlockKeyHash {
	size_t operator()(const BlockKey &k) const {
		return std::hash<uint64_t>()(
			(static_cast<uint64_t>(static_cast<uint32_t>(k.file_id)) << 32) ^ k.block_index);
	}
};

struct CacheEntry {
	BlockKey key;
	std::vector<uint8_t> bytes;
};

class BlockLruCache {
	std::mutex mutex_;
	std::list<CacheEntry> lru_;
	std::unordered_map<BlockKey, std::list<CacheEntry>::iterator, BlockKeyHash> map_;

	bool fetch_block_from_host(int32_t file_id,
	                           uint64_t block_offset,
	                           uint32_t want_len,
	                           std::vector<uint8_t> &out) {
		if (retrom_is_shutting_down()) {
			return false;
		}
		g_ipc.file_id = file_id;
		g_ipc.offset_lo = static_cast<uint32_t>(block_offset & 0xFFFFFFFFu);
		g_ipc.offset_hi = static_cast<uint32_t>(block_offset >> 32);
		g_ipc.length = want_len;
		g_ipc.bytes_read = 0;
		g_ipc.state.store(1, std::memory_order_release);

		MAIN_THREAD_ASYNC_EM_ASM({
			if (Module.shell && Module.shell.on_content_read) {
				Module.shell.on_content_read();
			}
		});

		while (g_ipc.state.load(std::memory_order_acquire) == 1 && !retrom_is_shutting_down()) {
			emscripten_futex_wait(reinterpret_cast<volatile void *>(&g_ipc.state), 1, 50.0);
		}

		int32_t final_state = g_ipc.state.load(std::memory_order_acquire);
		int32_t got = g_ipc.bytes_read;
		g_ipc.state.store(0, std::memory_order_release);

		if (final_state != 2 || got < 0 || static_cast<uint32_t>(got) > want_len) {
			return false;
		}
		out.assign(g_ipc.data, g_ipc.data + got);
		return true;
	}

public:
	ssize_t read_range(int32_t file_id,
	                   uint64_t file_size,
	                   uint8_t *dst,
	                   size_t len,
	                   uint64_t offset) {
		if (offset >= file_size || len == 0) {
			return 0;
		}
		uint64_t remaining = std::min<uint64_t>(len, file_size - offset);
		size_t copied = 0;

		std::lock_guard<std::mutex> lock(mutex_);
		while (copied < remaining) {
			uint64_t pos = offset + copied;
			uint64_t block_idx = pos / kBlockBytes;
			uint64_t block_off = block_idx * kBlockBytes;
			uint32_t within = static_cast<uint32_t>(pos - block_off);
			uint32_t block_len = static_cast<uint32_t>(
				std::min<uint64_t>(kBlockBytes, file_size - block_off));

			BlockKey key{file_id, block_idx};
			auto it = map_.find(key);
			if (it == map_.end()) {
				std::vector<uint8_t> fetched;
				if (!fetch_block_from_host(file_id, block_off, block_len, fetched)) {
					return copied > 0 ? static_cast<ssize_t>(copied) : -EIO;
				}
				if (lru_.size() >= kMaxCacheBlocks) {
					map_.erase(lru_.back().key);
					lru_.pop_back();
				}
				lru_.push_front(CacheEntry{key, std::move(fetched)});
				it = map_.emplace(key, lru_.begin()).first;
			} else {
				lru_.splice(lru_.begin(), lru_, it->second);
			}

			const auto &block = it->second->bytes;
			if (within >= block.size()) {
				break;
			}
			size_t take = std::min<size_t>(remaining - copied, block.size() - within);
			std::memcpy(dst + copied, block.data() + within, take);
			copied += take;
			if (block.size() < block_len) {
				break;
			}
		}
		return static_cast<ssize_t>(copied);
	}

	bool matches_cached_bytes(int32_t file_id,
	                          uint64_t file_size,
	                          const uint8_t *data,
	                          size_t len) {
		if (len != file_size || len == 0 || !data) {
			return false;
		}
		std::lock_guard<std::mutex> lock(mutex_);
		uint64_t offset = 0;
		while (offset < file_size) {
			uint64_t block_idx = offset / kBlockBytes;
			uint32_t expected_len = static_cast<uint32_t>(
				std::min<uint64_t>(kBlockBytes, file_size - offset));
			auto it = map_.find(BlockKey{file_id, block_idx});
			if (it == map_.end()) {
				return false;
			}
			const auto &block = it->second->bytes;
			if (block.size() != expected_len) {
				return false;
			}
			if (std::memcmp(data + offset, block.data(), expected_len) != 0) {
				return false;
			}
			offset += expected_len;
		}
		return true;
	}
};

BlockLruCache g_block_cache;

static constexpr size_t kMinMirrorDedupBytes = 1024;

bool is_unmodified_game_content_copy(const std::vector<uint8_t> &bytes) {
	if (bytes.size() < kMinMirrorDedupBytes) {
		return false;
	}
	auto it = g_content_by_size.find(static_cast<uint64_t>(bytes.size()));
	if (it == g_content_by_size.end()) {
		return false;
	}
	for (int32_t file_id : it->second) {
		if (file_id < 0 || static_cast<size_t>(file_id) >= g_content_read_count) {
			continue;
		}
		if (!g_content_was_read[static_cast<size_t>(file_id)].load(std::memory_order_relaxed)) {
			continue;
		}
		if (g_block_cache.matches_cached_bytes(
				file_id,
				static_cast<uint64_t>(bytes.size()),
				bytes.data(),
				bytes.size())) {
			return true;
		}
	}
	return false;
}

/* -------------------- Read-only /game Content I/O Backend -------------------- */

class RetromContentDataFile : public wasmfs::DataFile {
	int32_t file_id_;
	uint64_t size_bytes_;

	int open(wasmfs::oflags_t flags) override {
		if ((flags & O_ACCMODE) != O_RDONLY) {
			return -EROFS;
		}
		return 0;
	}
	int close() override { return 0; }
	ssize_t read(uint8_t *buf, size_t len, off_t offset) override {
		if (offset < 0) {
			return -EINVAL;
		}
		if (file_id_ >= 0 && static_cast<size_t>(file_id_) < g_content_read_count) {
			g_content_was_read[static_cast<size_t>(file_id_)].store(1, std::memory_order_relaxed);
		}
		return g_block_cache.read_range(
			file_id_, size_bytes_, buf, len, static_cast<uint64_t>(offset));
	}
	ssize_t write(const uint8_t *, size_t, off_t) override { return -EROFS; }
	int flush() override { return 0; }
	off_t getSize() override { return static_cast<off_t>(size_bytes_); }
	int setSize(off_t) override { return -EROFS; }

public:
	RetromContentDataFile(int32_t file_id, uint64_t size_bytes, wasmfs::backend_t backend)
		: DataFile(0444, backend), file_id_(file_id), size_bytes_(size_bytes) {}
};

class RetromContentDirectory : public wasmfs::Directory {
	struct ChildEntry {
		std::string name;
		std::shared_ptr<wasmfs::File> child;
	};
	std::vector<ChildEntry> entries_;
	std::unordered_map<std::string, size_t> by_exact_;
	std::unordered_map<std::string, size_t> by_lower_;

	ssize_t find_index(const std::string &name) const {
		auto it = by_exact_.find(name);
		if (it != by_exact_.end()) {
			return static_cast<ssize_t>(it->second);
		}
		auto lit = by_lower_.find(ascii_lower(name));
		if (lit != by_lower_.end()) {
			return static_cast<ssize_t>(lit->second);
		}
		return -1;
	}

public:
	RetromContentDirectory(mode_t mode, wasmfs::backend_t backend)
		: Directory(mode, backend) {}

	void add_child_internal(const std::string &name, std::shared_ptr<wasmfs::File> child) {
		if (find_index(name) >= 0) {
			return;
		}
		size_t idx = entries_.size();
		std::string low = ascii_lower(name);
		entries_.push_back(ChildEntry{name, std::move(child)});
		by_exact_.emplace(entries_.back().name, idx);
		by_lower_.emplace(std::move(low), idx);
	}

	std::shared_ptr<wasmfs::File> get_child_internal(const std::string &name) {
		ssize_t idx = find_index(name);
		return idx < 0 ? nullptr : entries_[static_cast<size_t>(idx)].child;
	}

protected:
	std::shared_ptr<wasmfs::File> getChild(const std::string &name) override {
		return get_child_internal(name);
	}
	std::shared_ptr<wasmfs::DataFile> insertDataFile(const std::string &, mode_t) override {
		return nullptr;
	}
	std::shared_ptr<wasmfs::Directory> insertDirectory(const std::string &, mode_t) override {
		return nullptr;
	}
	std::shared_ptr<wasmfs::Symlink> insertSymlink(const std::string &, const std::string &) override {
		return nullptr;
	}
	int insertMove(const std::string &, std::shared_ptr<wasmfs::File>) override {
		return -EROFS;
	}
	int removeChild(const std::string &) override { return -EROFS; }
	ssize_t getNumEntries() override { return static_cast<ssize_t>(entries_.size()); }
	wasmfs::Directory::MaybeEntries getEntries() override {
		std::vector<wasmfs::Directory::Entry> out;
		out.reserve(entries_.size());
		for (const auto &e : entries_) {
			out.push_back({e.name, e.child->kind, e.child->getIno()});
		}
		return {out};
	}
	std::string getName(std::shared_ptr<wasmfs::File> file) override {
		for (const auto &e : entries_) {
			if (e.child == file) {
				return e.name;
			}
		}
		return "";
	}
	bool maintainsFileIdentity() override { return true; }
};

class RetromContentBackend : public wasmfs::Backend {
	std::shared_ptr<RetromContentDirectory> root_dir_;

public:
	std::shared_ptr<wasmfs::DataFile> createFile(mode_t) override { return nullptr; }
	std::shared_ptr<wasmfs::Directory> createDirectory(mode_t mode) override {
		auto dir = std::make_shared<RetromContentDirectory>(mode, this);
		if (!root_dir_) {
			root_dir_ = dir;
			populate_tree();
		}
		return dir;
	}
	std::shared_ptr<wasmfs::Symlink> createSymlink(std::string) override { return nullptr; }

	void populate_tree() {
		for (const auto &spec : g_content_files) {
			auto parts = split_path(spec.rel_path);
			if (parts.empty()) {
				continue;
			}
			auto cur = root_dir_;
			for (size_t i = 0; i + 1 < parts.size(); ++i) {
				auto existing = cur->get_child_internal(parts[i]);
				std::shared_ptr<RetromContentDirectory> next_dir;
				if (existing && existing->is<wasmfs::Directory>()) {
					next_dir = std::static_pointer_cast<RetromContentDirectory>(existing);
				} else if (!existing) {
					next_dir = std::make_shared<RetromContentDirectory>(0555, this);
					next_dir->locked().setParent(cur);
					cur->add_child_internal(parts[i], next_dir);
				} else {
					cur = nullptr;
					break;
				}
				cur = next_dir;
			}
			if (!cur) {
				continue;
			}
			auto file = std::make_shared<RetromContentDataFile>(spec.id, spec.size_bytes, this);
			file->locked().setParent(cur);
			cur->add_child_internal(parts.back(), file);
		}
	}
};

/* -------------------- Thread-safe Writable Tracking /save Backend -------------------- */

void notify_save_write(const std::string &rel_path, const std::vector<uint8_t> &bytes) {
	if (g_seeding_saves.load(std::memory_order_acquire) || rel_path.empty()) {
		return;
	}
	char *path_copy = static_cast<char *>(std::malloc(rel_path.size() + 1));
	if (!path_copy) return;
	std::memcpy(path_copy, rel_path.c_str(), rel_path.size() + 1);

	uint8_t *data_copy = nullptr;
	uint32_t data_len = static_cast<uint32_t>(bytes.size());
	if (data_len > 0) {
		data_copy = static_cast<uint8_t *>(std::malloc(data_len));
		if (!data_copy) {
			std::free(path_copy);
			return;
		}
		std::memcpy(data_copy, bytes.data(), data_len);
	}

	MAIN_THREAD_ASYNC_EM_ASM({
		const path = UTF8ToString($0);
		const len = $2 >>> 0;
		const copy = len > 0 ? HEAPU8.slice($1, $1 + len) : new Uint8Array(0);
		_free($0);
		if ($1) _free($1);
		if (Module.shell && Module.shell.on_save_write) {
			Module.shell.on_save_write(path, copy);
		}
	}, path_copy, data_copy, data_len);
}

void notify_save_remove(const std::string &rel_path) {
	if (g_seeding_saves.load(std::memory_order_acquire) || rel_path.empty()) {
		return;
	}
	char *path_copy = static_cast<char *>(std::malloc(rel_path.size() + 1));
	if (!path_copy) return;
	std::memcpy(path_copy, rel_path.c_str(), rel_path.size() + 1);

	MAIN_THREAD_ASYNC_EM_ASM({
		const path = UTF8ToString($0);
		_free($0);
		if (Module.shell && Module.shell.on_save_remove) {
			Module.shell.on_save_remove(path);
		}
	}, path_copy);
}

class RetromSaveDataFile;

std::mutex g_save_files_mutex;
std::vector<std::weak_ptr<RetromSaveDataFile>> g_all_save_files;

class RetromSaveDataFile : public wasmfs::DataFile {
	std::vector<uint8_t> buffer_;
	std::string rel_path_;
	bool dirty_ = false;
	bool emitted_to_host_ = false;

	void sync_to_host() {
		if (g_seeding_saves.load(std::memory_order_acquire) || rel_path_.empty()) {
			return;
		}
		if (is_unmodified_game_content_copy(buffer_)) {
			if (emitted_to_host_) {
				emitted_to_host_ = false;
				notify_save_remove(rel_path_);
			}
			return;
		}
		emitted_to_host_ = true;
		notify_save_write(rel_path_, buffer_);
	}

	int open(wasmfs::oflags_t) override { return 0; }
	int close() override {
		if (dirty_) {
			dirty_ = false;
			sync_to_host();
		}
		return 0;
	}
	ssize_t write(const uint8_t *buf, size_t len, off_t offset) override {
		if (offset < 0) return -EINVAL;
		size_t end = static_cast<size_t>(offset) + len;
		if (end > buffer_.size()) {
			if (end > buffer_.max_size()) return -EIO;
			buffer_.resize(end);
		}
		if (len > 0) {
			std::memcpy(buffer_.data() + offset, buf, len);
		}
		if (!g_seeding_saves.load(std::memory_order_acquire)) {
			dirty_ = true;
		}
		return static_cast<ssize_t>(len);
	}
	ssize_t read(uint8_t *buf, size_t len, off_t offset) override {
		if (offset < 0) return -EINVAL;
		size_t off = static_cast<size_t>(offset);
		if (off >= buffer_.size()) return 0;
		size_t take = std::min(len, buffer_.size() - off);
		std::memcpy(buf, buffer_.data() + off, take);
		return static_cast<ssize_t>(take);
	}
	int flush() override {
		if (dirty_) {
			dirty_ = false;
			sync_to_host();
		}
		return 0;
	}
	off_t getSize() override { return static_cast<off_t>(buffer_.size()); }
	int setSize(off_t size) override {
		if (size < 0) return -EINVAL;
		if (static_cast<size_t>(size) > buffer_.max_size()) return -EFBIG;
		buffer_.resize(static_cast<size_t>(size));
		if (!g_seeding_saves.load(std::memory_order_acquire)) {
			dirty_ = true;
		}
		return 0;
	}

public:
	RetromSaveDataFile(mode_t mode, wasmfs::backend_t backend, std::string rel_path)
		: DataFile(mode, backend), rel_path_(std::move(rel_path)) {}

	void set_rel_path(std::string next_path, bool replaced_existing_host_entry = false) {
		rel_path_ = std::move(next_path);
		emitted_to_host_ = replaced_existing_host_entry;
	}

	void seed_bytes(const std::vector<uint8_t> &bytes) {
		buffer_ = bytes;
		dirty_ = false;
		emitted_to_host_ = true;
	}

	void flush_if_dirty_locked() {
		auto handle = locked();
		if (dirty_) {
			dirty_ = false;
			sync_to_host();
		}
	}

	void emit_current_snapshot() {
		sync_to_host();
	}
};

class RetromSaveDirectory : public wasmfs::Directory {
	struct ChildEntry {
		std::string name;
		std::string lower;
		std::shared_ptr<wasmfs::File> child;
	};
	std::string rel_prefix_;
	std::vector<ChildEntry> entries_;

	std::vector<ChildEntry>::iterator find_entry(const std::string &name) {
		for (auto it = entries_.begin(); it != entries_.end(); ++it) {
			if (it->name == name) return it;
		}
		std::string low = ascii_lower(name);
		for (auto it = entries_.begin(); it != entries_.end(); ++it) {
			if (it->lower == low) return it;
		}
		return entries_.end();
	}

	std::string child_rel_path(const std::string &name) const {
		return rel_prefix_.empty() ? name : (rel_prefix_ + "/" + name);
	}

public:
	RetromSaveDirectory(mode_t mode, wasmfs::backend_t backend, std::string rel_prefix)
		: Directory(mode, backend), rel_prefix_(std::move(rel_prefix)) {}

	std::shared_ptr<wasmfs::File> get_child_internal(const std::string &name) {
		auto it = find_entry(name);
		return it == entries_.end() ? nullptr : it->child;
	}

	std::shared_ptr<RetromSaveDirectory> ensure_subdir(const std::string &name) {
		auto existing = get_child_internal(name);
		if (existing && existing->is<wasmfs::Directory>()) {
			return std::static_pointer_cast<RetromSaveDirectory>(existing);
		}
		if (existing) {
			return nullptr;
		}
		auto dir = std::make_shared<RetromSaveDirectory>(0777, getBackend(), child_rel_path(name));
		dir->locked().setParent(std::static_pointer_cast<wasmfs::Directory>(shared_from_this()));
		entries_.push_back(ChildEntry{name, ascii_lower(name), dir});
		return dir;
	}

	void seed_file(const std::string &name, const std::vector<uint8_t> &bytes, bool overwrite) {
		auto it = find_entry(name);
		if (it != entries_.end()) {
			if (!overwrite) return;
			if (it->child->is<wasmfs::DataFile>()) {
				std::static_pointer_cast<RetromSaveDataFile>(it->child)->seed_bytes(bytes);
			}
			return;
		}
		auto file = std::make_shared<RetromSaveDataFile>(0666, getBackend(), child_rel_path(name));
		file->seed_bytes(bytes);
		file->locked().setParent(std::static_pointer_cast<wasmfs::Directory>(shared_from_this()));
		entries_.push_back(ChildEntry{name, ascii_lower(name), file});
		std::lock_guard<std::mutex> lock(g_save_files_mutex);
		g_all_save_files.push_back(file);
	}

protected:
	std::shared_ptr<wasmfs::File> getChild(const std::string &name) override {
		return get_child_internal(name);
	}

	std::shared_ptr<wasmfs::DataFile> insertDataFile(const std::string &name, mode_t mode) override {
		auto file = std::make_shared<RetromSaveDataFile>(mode, getBackend(), child_rel_path(name));
		entries_.push_back(ChildEntry{name, ascii_lower(name), file});
		{
			std::lock_guard<std::mutex> lock(g_save_files_mutex);
			g_all_save_files.push_back(file);
		}
		return file;
	}

	std::shared_ptr<wasmfs::Directory> insertDirectory(const std::string &name, mode_t mode) override {
		auto dir = std::make_shared<RetromSaveDirectory>(mode, getBackend(), child_rel_path(name));
		entries_.push_back(ChildEntry{name, ascii_lower(name), dir});
		return dir;
	}

	std::shared_ptr<wasmfs::Symlink> insertSymlink(const std::string &, const std::string &) override {
		return nullptr;
	}

	int removeChild(const std::string &name) override {
		auto it = find_entry(name);
		if (it == entries_.end()) {
			return 0;
		}
		std::string removed_path = child_rel_path(it->name);
		auto removed_child = it->child;
		removed_child->locked().setParent(nullptr);
		entries_.erase(it);
		if (removed_child->is<wasmfs::DataFile>()) {
			notify_save_remove(removed_path);
		}
		return 0;
	}

	int insertMove(const std::string &name, std::shared_ptr<wasmfs::File> file) override {
		auto old_parent = std::static_pointer_cast<RetromSaveDirectory>(file->locked().getParent());
		std::string old_path;
		if (old_parent) {
			for (auto it = old_parent->entries_.begin(); it != old_parent->entries_.end(); ++it) {
				if (it->child == file) {
					old_path = old_parent->child_rel_path(it->name);
					old_parent->entries_.erase(it);
					break;
				}
			}
		}
		auto existing = find_entry(name);
		bool replaced_data_file = false;
		if (existing != entries_.end()) {
			replaced_data_file = (existing->child != file && existing->child->is<wasmfs::DataFile>());
			existing->child->locked().setParent(nullptr);
			entries_.erase(existing);
		}
		std::string next_path = child_rel_path(name);
		entries_.push_back(ChildEntry{name, ascii_lower(name), file});
		if (file->is<wasmfs::DataFile>()) {
			auto sf = std::static_pointer_cast<RetromSaveDataFile>(file);
			sf->set_rel_path(next_path, replaced_data_file);
			if (!old_path.empty() && old_path != next_path) {
				notify_save_remove(old_path);
			}
			sf->emit_current_snapshot();
		} else if (replaced_data_file) {
			notify_save_remove(next_path);
		}
		return 0;
	}

	ssize_t getNumEntries() override { return static_cast<ssize_t>(entries_.size()); }

	wasmfs::Directory::MaybeEntries getEntries() override {
		std::vector<wasmfs::Directory::Entry> out;
		out.reserve(entries_.size());
		for (const auto &e : entries_) {
			out.push_back({e.name, e.child->kind, e.child->getIno()});
		}
		return {out};
	}

	std::string getName(std::shared_ptr<wasmfs::File> file) override {
		for (const auto &e : entries_) {
			if (e.child == file) {
				return e.name;
			}
		}
		return "";
	}

	bool maintainsFileIdentity() override { return true; }
};

class RetromSaveBackend : public wasmfs::Backend {
	std::shared_ptr<RetromSaveDirectory> root_dir_;

public:
	std::shared_ptr<wasmfs::DataFile> createFile(mode_t mode) override {
		return std::make_shared<RetromSaveDataFile>(mode, this, "");
	}
	std::shared_ptr<wasmfs::Directory> createDirectory(mode_t mode) override {
		auto dir = std::make_shared<RetromSaveDirectory>(mode, this, "");
		if (!root_dir_) {
			root_dir_ = dir;
			seed_restored_files();
		}
		return dir;
	}
	std::shared_ptr<wasmfs::Symlink> createSymlink(std::string) override { return nullptr; }

	void seed_one(const std::string &rel_path, const std::vector<uint8_t> &bytes, bool overwrite) {
		if (!root_dir_) return;
		auto parts = split_path(normalize_rel_path(rel_path));
		if (parts.empty()) return;
		auto cur = root_dir_;
		for (size_t i = 0; i + 1 < parts.size(); ++i) {
			cur = cur->ensure_subdir(parts[i]);
			if (!cur) return;
		}
		cur->seed_file(parts.back(), bytes, overwrite);
	}

	void seed_restored_files() {
		g_seeding_saves.store(true, std::memory_order_release);
		for (const auto &seed : g_seed_saves) {
			seed_one(seed.rel_path, seed.bytes, true);
		}
		g_seeding_saves.store(false, std::memory_order_release);
	}
};

} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE
void *retrom_content_init_shared(void) {
	g_ipc.state.store(0, std::memory_order_relaxed);
	g_content_files.clear();
	g_content_by_size.clear();
	g_content_was_read.reset();
	g_content_read_count = 0;
	g_seed_saves.clear();
	return &g_ipc;
}

EMSCRIPTEN_KEEPALIVE
void *retrom_content_data_ptr(void) {
	return g_ipc.data;
}

EMSCRIPTEN_KEEPALIVE
void retrom_content_add_file(const char *rel_path, uint32_t size_lo, uint32_t size_hi) {
	if (!rel_path) return;
	std::string norm = normalize_rel_path(rel_path);
	if (norm.empty()) return;
	int32_t id = static_cast<int32_t>(g_content_files.size());
	uint64_t size = (static_cast<uint64_t>(size_hi) << 32) | static_cast<uint64_t>(size_lo);
	g_content_files.push_back(ContentFileSpec{id, std::move(norm), size});
	if (size >= kMinMirrorDedupBytes) {
		g_content_by_size[size].push_back(id);
	}
}

EMSCRIPTEN_KEEPALIVE
void retrom_save_seed_file(const char *rel_path, const uint8_t *data, uint32_t len) {
	if (!rel_path) return;
	std::string norm = normalize_rel_path(rel_path);
	if (norm.empty()) return;
	std::vector<uint8_t> bytes;
	if (data && len > 0) {
		bytes.assign(data, data + len);
	}
	g_seed_saves.push_back(SeedSaveSpec{std::move(norm), std::move(bytes)});
}

void retrom_wasmfs_init(void) {
	g_content_read_count = g_content_files.size();
	g_content_was_read = std::make_unique<std::atomic<uint8_t>[]>(g_content_read_count);
	for (size_t i = 0; i < g_content_read_count; ++i) {
		g_content_was_read[i].store(0, std::memory_order_relaxed);
	}

	auto content_backend = wasmfs::wasmFS.addBackend(std::make_unique<RetromContentBackend>());
	wasmfs_create_directory("/game", 0555, reinterpret_cast<::backend_t>(content_backend));

	auto save_backend = wasmfs::wasmFS.addBackend(std::make_unique<RetromSaveBackend>());
	wasmfs_create_directory("/save", 0777, reinterpret_cast<::backend_t>(save_backend));
}

EMSCRIPTEN_KEEPALIVE
void retrom_save_flush_all(void) {
	std::vector<std::shared_ptr<RetromSaveDataFile>> live;
	{
		std::lock_guard<std::mutex> lock(g_save_files_mutex);
		for (auto it = g_all_save_files.begin(); it != g_all_save_files.end();) {
			if (auto sp = it->lock()) {
				live.push_back(std::move(sp));
				++it;
			} else {
				it = g_all_save_files.erase(it);
			}
		}
	}
	for (auto &sp : live) {
		sp->flush_if_dirty_locked();
	}
}

void retrom_content_abort(void) {
	g_ipc.state.store(-2, std::memory_order_release);
	emscripten_futex_wake(reinterpret_cast<volatile void *>(&g_ipc.state), INT_MAX);
}

} // extern "C"

#endif /* __EMSCRIPTEN__ */
