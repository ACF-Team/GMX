#include "editor_qt/logic/pictures.h"

#include "editor/files.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		constexpr std::uint32_t Magic = 0x50584d47;
		constexpr int Threads = 3;

		/// Before a texture's name, the files it's from and its bytes
		struct Record
		{
			std::uint32_t magic = Magic;
			std::uint32_t nameSize = 0;
			std::uint32_t filesSize = 0;
			std::uint32_t textureSize = 0;
			std::uint64_t stamp = 0;
			std::uint16_t width = 0;
			std::uint16_t height = 0;
			std::uint8_t format = 0;
			std::uint8_t clear = 0;
			std::uint8_t missing = 0;
			std::uint8_t rest = 0;

			std::uint64_t Size() const { return sizeof(Record) + std::uint64_t(nameSize) + filesSize + textureSize; }
			bool Right() const
			{
				constexpr std::uint32_t most = 1 << 24;
				return magic == Magic && nameSize < most && filesSize < most && textureSize < most && format <= static_cast<std::uint8_t>(world::TexelFormat::Dxt5) &&
					(textureSize == 0 || textureSize == world::MipBytes(static_cast<world::TexelFormat>(format), width, height));
			}
		};
		static_assert(sizeof(Record) == 32);
	}

	struct PictureFile::Opened
	{
		std::shared_ptr<FileLock> lock;
		std::fstream file;
		/// Where each one's record is
		std::unordered_map<std::string, std::uint64_t> places;
		std::uint64_t end = 0;
	};

	PictureFile::PictureFile(std::filesystem::path path)
	{
		if (path.empty())
			return;
		auto open = std::make_unique<Opened>();
		try
		{
			MakeFolder(path.parent_path());
			auto lock = path;
			lock += ".lock";
			open->lock = FileLock::Take(lock);
		}
		catch (const FileProblem&)
		{
			return;
		}
		constexpr auto how = std::ios::in | std::ios::out | std::ios::binary;
		std::error_code error;
		const auto size = std::filesystem::file_size(path, error);
		open->file.open(path, error || size > Most ? how | std::ios::trunc : how);
		std::string name;
		for (Record record; open->file && open->end + sizeof(record) <= size; open->end += record.Size())
		{
			open->file.seekg(static_cast<std::streamoff>(open->end));
			open->file.read(reinterpret_cast<char*>(&record), sizeof(record));
			// one that was cut short is written over
			if (!open->file || !record.Right() || record.Size() > size - open->end)
				break;
			name.resize(record.nameSize);
			open->file.read(name.data(), record.nameSize);
			open->places[name] = open->end;
		}
		open->file.clear();
		if (open->file.is_open())
			open_ = std::move(open);
	}

	PictureFile::~PictureFile() = default;

	std::optional<SmallTexture> PictureFile::Find(const std::string& name, const GameFiles& files)
	{
		SmallTexture small;
		Record record;
		std::string from;
		{
			std::scoped_lock lock(mutex_);
			const auto place = open_ ? open_->places.find(name) : decltype(open_->places)::iterator();
			if (!open_ || place == open_->places.end())
				return std::nullopt;
			auto& file = open_->file;
			file.clear();
			file.seekg(static_cast<std::streamoff>(place->second));
			file.read(reinterpret_cast<char*>(&record), sizeof(record));
			if (!file || !record.Right())
				return std::nullopt;
			file.seekg(record.nameSize, std::ios::cur);
			from.resize(record.filesSize);
			file.read(from.data(), record.filesSize);
			if (record.textureSize > 0)
			{
				auto& mip = small.texture.mips.emplace_back(record.textureSize);
				file.read(reinterpret_cast<char*>(mip.data()), record.textureSize);
			}
			if (!file)
				return std::nullopt;
		}
		for (std::size_t at = 0; at < from.size();)
		{
			const auto end = std::min(from.find('\n', at), from.size());
			small.files.push_back(from.substr(at, end - at));
			at = end + 1;
		}
		if (StampOf(files, small.files) != record.stamp)
			return std::nullopt;
		small.texture.width = record.width;
		small.texture.height = record.height;
		small.texture.format = static_cast<world::TexelFormat>(record.format);
		small.clear = record.clear != 0;
		small.missing = record.missing != 0;
		return small;
	}

	void PictureFile::Put(const std::string& name, const SmallTexture& small, const GameFiles& files)
	{
		std::string from;
		for (const auto& each : small.files)
			from += (from.empty() ? "" : "\n") + each;
		Record record;
		record.nameSize = static_cast<std::uint32_t>(name.size());
		record.filesSize = static_cast<std::uint32_t>(from.size());
		record.textureSize = small.texture.mips.empty() ? 0 : static_cast<std::uint32_t>(small.texture.mips[0].size());
		record.stamp = StampOf(files, small.files);
		record.width = static_cast<std::uint16_t>(small.texture.width);
		record.height = static_cast<std::uint16_t>(small.texture.height);
		record.format = static_cast<std::uint8_t>(small.texture.format);
		record.clear = small.clear;
		record.missing = small.missing;
		std::string bytes(reinterpret_cast<const char*>(&record), sizeof(record));
		bytes += name;
		bytes += from;
		if (record.textureSize > 0)
			bytes.append(reinterpret_cast<const char*>(small.texture.mips[0].data()), record.textureSize);
		std::scoped_lock lock(mutex_);
		if (!open_ || !record.Right() || open_->end > Most)
			return;
		auto& file = open_->file;
		file.clear();
		file.seekp(static_cast<std::streamoff>(open_->end));
		file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
		if (!file)
			return;
		open_->places[name] = open_->end;
		open_->end += bytes.size();
	}

	MaterialPictures::MaterialPictures(std::filesystem::path file, int size, std::function<void()> arrived) : size_(size), arrived_(std::move(arrived)), file_(std::move(file))
	{
		for (int i = 0; i < Threads; ++i)
			threads_.emplace_back([this](std::stop_token stop) { Work(stop); });
	}

	MaterialPictures::~MaterialPictures()
	{
		for (auto& thread : threads_)
			thread.request_stop();
	}

	void MaterialPictures::Use(std::shared_ptr<const GameFiles> files)
	{
		std::scoped_lock lock(mutex_);
		files_ = std::move(files);
		pictures_.clear();
		used_.clear();
		bytes_ = 0;
		wake_.notify_all();
	}

	std::shared_ptr<const Picture> MaterialPictures::Of(const std::string& material)
	{
		std::scoped_lock lock(mutex_);
		if (const auto found = pictures_.find(material); found != pictures_.end())
		{
			used_.splice(used_.begin(), used_, found->second.used);
			return found->second.picture;
		}
		if (std::ranges::contains(making_, material))
			return nullptr;
		if (const auto asked = std::ranges::find(waiting_, material); asked != waiting_.end())
			waiting_.erase(asked);
		else if (waiting_.size() >= MostWaiting)
			waiting_.erase(waiting_.begin());
		waiting_.push_back(material);
		wake_.notify_one();
		return nullptr;
	}

	void MaterialPictures::Work(std::stop_token stop)
	{
		std::unique_lock lock(mutex_);
		while (wake_.wait(lock, stop, [this] { return files_ && !waiting_.empty(); }))
		{
			const auto name = std::move(waiting_.back());
			waiting_.pop_back();
			making_.push_back(name);
			const auto files = files_;
			lock.unlock();
			auto small = file_.Find(name, *files);
			if (!small)
			{
				small = SmallTextureOf(*files, name, size_);
				file_.Put(name, *small, *files);
			}
			auto picture = std::make_shared<const Picture>(PictureOf(*small, size_));
			lock.lock();
			std::erase(making_, name);
			if (files != files_)
				continue;
			bytes_ += picture->pixels.size();
			used_.push_front(name);
			pictures_[name] = {std::move(picture), used_.begin()};
			while (bytes_ > MostBytes)
			{
				const auto oldest = pictures_.find(used_.back());
				bytes_ -= oldest->second.picture->pixels.size();
				pictures_.erase(oldest);
				used_.pop_back();
			}
			if (!std::exchange(told_, true))
			{
				lock.unlock();
				arrived_();
				lock.lock();
			}
		}
	}

	void MaterialPictures::TakeArrived()
	{
		std::scoped_lock lock(mutex_);
		told_ = false;
	}

	std::size_t MaterialPictures::Bytes() const
	{
		std::scoped_lock lock(mutex_);
		return bytes_;
	}

	bool MaterialPictures::Busy() const
	{
		std::scoped_lock lock(mutex_);
		return files_ && (!waiting_.empty() || !making_.empty());
	}
}
