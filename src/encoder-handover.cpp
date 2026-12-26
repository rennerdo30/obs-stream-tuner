// SPDX-License-Identifier: GPL-2.0-or-later
#include "encoder-handover.hpp"

#include "log.hpp"
#include "stream-header.hpp"

#include <obs.hpp>
#include <util/platform.h>

#include <algorithm>
#include <cstring>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <chrono>
#include <deque>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>

namespace {

// The tables come early in the encoder object, which is a lot larger than this.
constexpr size_t kSearchBytes = 1200;
// The second encoder has to deliver by then, or the first one goes on.
constexpr size_t kMaximumHeldFrames = 30;
constexpr double kSmoothing = 0.05;
constexpr int kMaximumFailures = 3; // to create the second encoder
constexpr const char *kPreset = "preset";
constexpr const char *kBitrate = "bitrate";

bool isAmf(const obs_encoder_info &functions)
{
	return std::string_view(functions.id).find("amf") != std::string_view::npos;
}

// The AMD encoder of OBS uses a faster preset if the graphics card has no room
// for the wanted one, and only tells the log. While this exists, messages of
// this thread are searched for it. All messages still reach the log of OBS.
class PresetFromLog {
public:
	PresetFromLog() : thread(std::this_thread::get_id())
	{
		base_get_log_handler(&original, &parameter);
		current = this;
		// The same parameter as before, so that a message on another thread cannot
		// meet a handler that does not fit.
		base_set_log_handler(handle, parameter);
	}
	~PresetFromLog()
	{
		base_set_log_handler(original, parameter);
		current = nullptr;
	}
	PresetFromLog(const PresetFromLog &) = delete;
	PresetFromLog &operator=(const PresetFromLog &) = delete;

	std::string preset; // empty if there was no such message

private:
	static void handle(int level, const char *format, va_list arguments, void *parameter)
	{
		va_list copy;
		va_copy(copy, arguments);
		const std::lock_guard lock(handlerMutex);
		if (PresetFromLog *const self = current; self && std::this_thread::get_id() == self->thread)
			self->search(format, copy);
		va_end(copy);
		if (original)
			original(level, format, arguments, parameter);
	}
	void search(const char *format, va_list arguments)
	{
		char text[2048];
		std::vsnprintf(text, sizeof(text), format, arguments);
		const std::string_view message(text);
		constexpr std::string_view kLabel = "\tpreset:";
		const size_t label = message.find(kLabel);
		if (label == std::string_view::npos)
			return;
		const size_t start = message.find_first_not_of(" \t", label + kLabel.size());
		if (start != std::string_view::npos && message[start] != '\n')
			preset = message.substr(start, message.find('\n', start) - start);
	}

	// Static, because a message may still arrive when the object is gone.
	static inline std::recursive_mutex handlerMutex;
	static inline log_handler_t original = nullptr;
	static inline PresetFromLog *current = nullptr;
	void *parameter = nullptr;
	const std::thread::id thread;
};

struct Packet {
	encoder_packet info{};
	std::vector<uint8_t> data;

	explicit Packet(const encoder_packet &packet) : info(packet), data(packet.data, packet.data + packet.size) {}
	void giveTo(encoder_packet *packet)
	{
		packet->data = data.data();
		packet->size = data.size();
		packet->pts = info.pts;
		packet->dts = info.dts;
		packet->type = info.type;
		packet->keyframe = info.keyframe;
		packet->priority = info.priority;
		packet->drop_priority = info.drop_priority;
	}
};

// The AMD encoder of OBS ignores the first change of its settings, whatever it is.
void firstUpdate(const obs_encoder_info &functions, void *encoder, obs_data_t *settings)
{
	if (isAmf(functions))
		functions.update(encoder, settings);
}

// Runs one real encoder, or two during a handover. Opening and closing encoders
// takes a while, above all with a busy graphics card, so other threads do that.
class Handover {
public:
	Handover(obs_encoder_t *encoder, const obs_encoder_info &functions, void *first)
		: functions(functions),
		  encoder(encoder),
		  running(first)
	{
		status.ready = true;
	}
	~Handover()
	{
		if (opening.valid())
			prepared = opening.get();
		if (prepared.encoder)
			functions.destroy(prepared.encoder);
		if (next)
			functions.destroy(next);
		functions.destroy(running);
	}

	void request(int step, const EncoderSettings &settings)
	{
		std::lock_guard lock(mutex);
		wanted = {step, settings};
		updatePending();
	}
	void withdraw()
	{
		std::lock_guard lock(mutex);
		wanted.reset();
		unwanted = opening.valid();
		close(prepared.encoder);
		if (next)
			cancel("no longer needed");
		updatePending();
	}
	HandoverStatus currentStatus()
	{
		std::lock_guard lock(mutex);
		return status;
	}

	const obs_encoder_info functions; // the real ones

	// encodeWith(encoder, first, last, packet, received): first and last say
	// whether it is the first and last encoder that gets this frame.
	template<typename Encode>
	bool encode(int64_t pts, encoder_packet *packet, bool *received, const Encode &encodeWith)
	{
		std::lock_guard lock(mutex);
		*received = false;
		prepare();
		if (!next && prepared.encoder && isKeyframeTime(pts))
			begin(pts);

		const uint64_t start = os_gettime_ns();
		encoder_packet fromRunning = *packet;
		bool gotRunning = false;
		if (!encodeWith(running, true, !next, &fromRunning, &gotRunning))
			return false;
		const double share = static_cast<double>(os_gettime_ns() - start) /
				     static_cast<double>(video_output_get_frame_time(obs_encoder_video(encoder)));
		status.callShare += (share - status.callShare) * kSmoothing;

		if (next) {
			encoder_packet fromNext = *packet;
			bool gotNext = false;
			if (!encodeWith(next, false, true, &fromNext, &gotNext))
				cancel("the second encoder failed");
			else if (gotNext)
				nextPackets.emplace_back(fromNext);
		}
		if (gotRunning)
			sort(fromRunning, pts, packet, received);
		if (next && atKeyframe && (!nextPackets.empty() || held.size() > kMaximumHeldFrames))
			decide();
		if (!*received && !ready.empty()) {
			delivered = std::move(ready.front());
			ready.pop_front();
			delivered->giveTo(packet);
			*received = true;
		}
		updatePending();
		return true;
	}

	bool update(obs_data_t *settings)
	{
		std::lock_guard lock(mutex);
		if (prepared.encoder)
			functions.update(prepared.encoder, settings);
		if (next)
			functions.update(next, settings);
		return functions.update(running, settings);
	}
	// OBS reads this without a lock, also while another encoder takes over. The
	// copy stays for the whole stream, it has to be the same for all of them.
	bool copied(bool (*function)(void *, uint8_t **, size_t *), std::vector<uint8_t> &copy, uint8_t **data,
		    size_t *size)
	{
		std::lock_guard lock(mutex);
		if (copy.empty()) {
			if (!function(running, data, size) || !*data || !*size)
				return false;
			copy.assign(*data, *data + *size);
		}
		*data = copy.data();
		*size = copy.size();
		return true;
	}
	bool extraData(uint8_t **data, size_t *size) { return copied(functions.get_extra_data, extraCopy, data, size); }
	bool seiData(uint8_t **data, size_t *size) { return copied(functions.get_sei_data, seiCopy, data, size); }

	// Calls a function of the running encoder that only reads.
	template<typename Read> auto read(const Read &read)
	{
		std::lock_guard lock(mutex);
		return read(functions, running);
	}

private:
	bool isKeyframeTime(int64_t pts) const
	{
		return keyframeInterval > 0 && pts > lastKeyframe && (pts - lastKeyframe) % keyframeInterval == 0;
	}

	struct Opened {
		void *encoder = nullptr;
		int step = -1;
		int bitrate = 0;
		double milliseconds = 0;
		std::string wantedPreset, preset; // the second is empty if it is not known
	};

	void updatePending() { status.pending = wanted || (opening.valid() && !unwanted) || prepared.encoder || next; }

	// Closes it on another thread and forgets it.
	void close(void *&unused)
	{
		std::erase_if(closing, [](const std::future<void> &task) {
			return task.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
		});
		if (unused)
			closing.push_back(std::async(std::launch::async, functions.destroy, unused));
		unused = nullptr;
	}

	static Opened open(const obs_encoder_info &functions, obs_encoder_t *encoder, const OBSData &settings, int step)
	{
		Opened result;
		result.step = step;
		result.bitrate = static_cast<int>(obs_data_get_int(settings, kBitrate));
		result.wantedPreset = obs_data_get_string(settings, kPreset);
		const uint64_t start = os_gettime_ns();
		if (isAmf(functions)) {
			static std::mutex oneAtATime;
			std::lock_guard lock(oneAtATime);
			PresetFromLog search;
			result.encoder = functions.create(settings, encoder);
			result.preset = search.preset;
		} else {
			result.encoder = functions.create(settings, encoder);
		}
		result.milliseconds = static_cast<double>(os_gettime_ns() - start) / 1e6;
		if (result.encoder)
			firstUpdate(functions, result.encoder, settings);
		else // OBS would show this message for a later, unrelated problem
			obs_encoder_set_last_error(encoder, nullptr);
		return result;
	}

	// Gets the second encoder ready while the first one works.
	void prepare()
	{
		if (opening.valid() && opening.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
			takeOpened(opening.get());
		if (wanted)
			close(prepared.encoder); // for something else than what is wanted now
		if (!wanted || opening.valid() || next)
			return;
		// OBS fills in the defaults only in the settings of the encoder itself.
		OBSDataAutoRelease settings = obs_encoder_defaults(functions.id);
		OBSDataAutoRelease current = obs_encoder_get_settings(encoder);
		obs_data_apply(settings, current);
		for (const auto &[name, value] : wanted->second)
			obs_data_set_string(settings, name.c_str(), value.c_str());
		unwanted = false;
		opening = std::async(std::launch::async, open, functions, encoder, OBSData(settings.Get()), wanted->first);
		wanted.reset();
	}

	void takeOpened(Opened opened)
	{
		if (unwanted || wanted) {
			unwanted = false;
			return close(opened.encoder);
		}
		if (!opened.encoder) {
			LOG(LOG_WARNING, "Encoder step %d could not be started", opened.step);
			if (++failedStarts >= kMaximumFailures)
				status.rejected = opened.step;
			return;
		}
		failedStarts = 0;
		if (!opened.preset.empty() && opened.preset != opened.wantedPreset) {
			LOG(LOG_INFO, "The graphics card has no room for '%s', only for '%s'", opened.wantedPreset.c_str(),
			    opened.preset.c_str());
			status.rejected = opened.step;
			return close(opened.encoder);
		}
		// The connection may have changed meanwhile.
		OBSDataAutoRelease current = obs_encoder_get_settings(encoder);
		if (obs_data_get_int(current, kBitrate) != opened.bitrate)
			functions.update(opened.encoder, current);
		prepared = std::move(opened);
	}

	void begin(int64_t pts)
	{
		next = std::exchange(prepared.encoder, nullptr);
		nextStep = prepared.step;
		switchAt = pts;
		atKeyframe = false;
	}

	// Decides what happens with a packet of the running encoder.
	void sort(const encoder_packet &from, int64_t pts, encoder_packet *packet, bool *received)
	{
		const int64_t frame = std::max<int64_t>(1, from.timebase_num);
		status.waitingFrames += (static_cast<double>((pts - from.pts) / frame) - status.waitingFrames) * kSmoothing;
		if (from.keyframe) {
			if (lastKeyframe >= 0)
				keyframeInterval = std::max(keyframeInterval, from.pts - lastKeyframe);
			lastKeyframe = from.pts;
		}
		if (next && !atKeyframe && from.pts >= switchAt) {
			if (from.pts == switchAt && from.keyframe)
				atKeyframe = true; // everything before it is out
			else
				cancel("the keyframe came at another time");
		}
		if (atKeyframe) {
			held.emplace_back(from); // in case the first encoder has to go on
		} else if (ready.empty()) {
			*packet = from;
			*received = true;
		} else {
			ready.emplace_back(from);
		}
	}

	std::vector<uint8_t> header(void *of) const
	{
		uint8_t *data = nullptr;
		size_t size = 0;
		if (!functions.get_extra_data || !functions.get_extra_data(of, &data, &size) || !data)
			return {};
		return {data, data + size};
	}

	void decide()
	{
		if (nextPackets.empty())
			return cancel("the second encoder was too slow");
		if (nextPackets.front().info.pts != switchAt || !nextPackets.front().info.keyframe)
			return cancel("the second encoder did not start with the keyframe");
		// The platform gets the header only once, when the stream starts.
		const bool h264 = functions.codec && std::string_view(functions.codec) == "h264";
		if (!fitsIntoStream(header(running), header(next), h264)) {
			status.rejected = nextStep;
			return cancel("its stream header is different");
		}
		close(running);
		running = std::exchange(next, nullptr);
		std::move(nextPackets.begin(), nextPackets.end(), std::back_inserter(ready));
		nextPackets.clear();
		held.clear();
		atKeyframe = false;
		status.step = nextStep;
		++status.changes;
		LOG(LOG_INFO, "Encoder step %d took over (opened in %.0f ms)", nextStep, prepared.milliseconds);
	}

	void cancel(const char *reason)
	{
		LOG(LOG_INFO, "Encoder step %d not used: %s", nextStep, reason);
		close(next);
		nextPackets.clear();
		std::move(held.begin(), held.end(), std::back_inserter(ready));
		held.clear();
		atKeyframe = false;
	}

	obs_encoder_t *const encoder;
	std::mutex mutex;
	HandoverStatus status;

	void *running = nullptr;
	int64_t lastKeyframe = -1;
	int64_t keyframeInterval = 0;
	std::deque<Packet> ready; // to be delivered, one for each frame that comes in
	std::optional<Packet> delivered; // OBS reads it until the next frame

	std::vector<uint8_t> extraCopy, seiCopy;

	std::optional<std::pair<int, EncoderSettings>> wanted;
	int failedStarts = 0;
	std::future<Opened> opening;
	bool unwanted = false; // what is being opened
	Opened prepared;       // waits for the next keyframe
	std::vector<std::future<void>> closing; // waits for them when this object goes

	void *next = nullptr;
	int nextStep = -1;
	int64_t switchAt = 0;
	bool atKeyframe = false;        // the running encoder has reached switchAt
	std::deque<Packet> held;        // of the running encoder from there on
	std::deque<Packet> nextPackets; // of the second one
};

using Create = void *(*)(obs_data_t *, obs_encoder_t *);

std::mutex registryMutex;
std::map<obs_encoder_t *, Create> originalCreate;
std::map<obs_encoder_t *, Handover *> active; // between create and destroy

Handover *self(void *data)
{
	return static_cast<Handover *>(data);
}

void destroy(void *data)
{
	{
		std::lock_guard lock(registryMutex);
		std::erase_if(active, [&](const auto &entry) { return entry.second == data; });
	}
	delete self(data);
}

bool encodeFrame(void *data, encoder_frame *frame, encoder_packet *packet, bool *received)
{
	return self(data)->encode(frame->pts, packet, received,
				  [&](void *encoder, bool, bool, encoder_packet *out, bool *got) {
					  return self(data)->functions.encode(encoder, frame, out, got);
				  });
}

// OBS passes the texture from one user to the next with keys. In between the two
// encoders it has the key that OBS expects at the end. So it is right even if
// the second one fails and never touches the texture.
template<typename Encode>
bool encodeShared(void *data, int64_t pts, uint64_t lockKey, uint64_t *nextKey, encoder_packet *packet, bool *received,
		  const Encode &encodeOne)
{
	uint64_t between = *nextKey;
	return self(data)->encode(pts, packet, received,
				  [&](void *encoder, bool first, bool last, encoder_packet *out, bool *got) {
					  return encodeOne(encoder, first ? lockKey : between, last ? nextKey : &between,
							   out, got);
				  });
}

bool encodeTexture(void *data, uint32_t handle, int64_t pts, uint64_t lockKey, uint64_t *nextKey,
		   encoder_packet *packet, bool *received)
{
	return encodeShared(data, pts, lockKey, nextKey, packet, received,
			    [&](void *encoder, uint64_t lock, uint64_t *next, encoder_packet *out, bool *got) {
				    return self(data)->functions.encode_texture(encoder, handle, pts, lock, next, out,
										got);
			    });
}

bool encodeTexture2(void *data, encoder_texture *texture, int64_t pts, uint64_t lockKey, uint64_t *nextKey,
		    encoder_packet *packet, bool *received)
{
	return encodeShared(data, pts, lockKey, nextKey, packet, received,
			    [&](void *encoder, uint64_t lock, uint64_t *next, encoder_packet *out, bool *got) {
				    return self(data)->functions.encode_texture2(encoder, texture, pts, lock, next, out,
										 got);
			    });
}

bool update(void *data, obs_data_t *settings)
{
	return self(data)->update(settings);
}

bool extraData(void *data, uint8_t **extra, size_t *size)
{
	return self(data)->extraData(extra, size);
}

bool seiData(void *data, uint8_t **sei, size_t *size)
{
	return self(data)->seiData(sei, size);
}

void videoInfo(void *data, video_scale_info *info)
{
	self(data)->read([&](const obs_encoder_info &functions, void *encoder) {
		functions.get_video_info(encoder, info);
		return 0;
	});
}

// Only the part of the table that is the same in all supported versions is used.
std::vector<obs_encoder_info *> findTables(obs_encoder_t *encoder)
{
	std::vector<obs_encoder_info *> tables;
	const char *const codec = obs_encoder_get_codec(encoder);
	auto *const start = reinterpret_cast<uint8_t *>(encoder);
	for (size_t offset = 0; offset < kSearchBytes; offset += sizeof(void *)) {
		auto *const table = reinterpret_cast<obs_encoder_info *>(start + offset);
		if (table->id == obs_encoder_get_id(encoder) && table->type == OBS_ENCODER_VIDEO && table->codec == codec)
			tables.push_back(table);
	}
	return tables;
}

template<typename Function> void replace(Function &function, Function with)
{
	if (function)
		function = with;
}

// OBS calls this instead of the function of the encoder.
void *create(obs_data_t *settings, obs_encoder_t *encoder)
{
	Create original = nullptr;
	{
		std::lock_guard lock(registryMutex);
		original = originalCreate[encoder];
	}
	// OBS copied the table with this function into use just before the call.
	obs_encoder_info *table = nullptr;
	for (obs_encoder_info *const candidate : findTables(encoder)) {
		if (candidate->create == create) {
			table = candidate;
			break;
		}
	}
	void *const real = original(settings, encoder);
	if (!real || !table)
		return real;

	// An encoder can pass on to another one here, which replaces the table.
	obs_encoder_info functions{};
	std::memcpy(&functions, table, offsetof(obs_encoder_info, encode_texture2) + sizeof(functions.encode_texture2));
	if (functions.create == create)
		functions.create = original;
	firstUpdate(functions, real, settings);
	auto *const handover = new Handover(encoder, functions, real);
	replace(table->destroy, destroy);
	replace(table->encode, encodeFrame);
	replace(table->encode_texture, encodeTexture);
	replace(table->encode_texture2, encodeTexture2);
	replace(table->update, update);
	replace(table->get_extra_data, extraData);
	replace(table->get_sei_data, seiData);
	replace(table->get_video_info, videoInfo);
	std::lock_guard lock(registryMutex);
	active[encoder] = handover;
	LOG(LOG_INFO, "Encoder '%s' can change its quality while it runs", functions.id);
	return handover;
}

} // namespace

bool installHandover(obs_encoder_t *encoder)
{
	if (obs_encoder_active(encoder))
		return false;
	const std::vector<obs_encoder_info *> tables = findTables(encoder);
	if (tables.empty())
		return false;
	// The last one is the original, from which OBS starts each time.
	obs_encoder_info *const table = tables.back();
	if (table->create == create)
		return true;
	if (!table->create || !table->destroy || !table->update)
		return false;
	std::lock_guard lock(registryMutex);
	originalCreate[encoder] = table->create;
	table->create = create;
	return true;
}

void requestHandover(obs_encoder_t *encoder, int step, const EncoderSettings &settings)
{
	std::lock_guard lock(registryMutex);
	if (const auto it = active.find(encoder); it != active.end())
		it->second->request(step, settings);
}

void withdrawHandover(obs_encoder_t *encoder)
{
	std::lock_guard lock(registryMutex);
	if (const auto it = active.find(encoder); it != active.end())
		it->second->withdraw();
}

HandoverStatus handoverStatus(obs_encoder_t *encoder)
{
	std::lock_guard lock(registryMutex);
	const auto it = active.find(encoder);
	return it == active.end() ? HandoverStatus() : it->second->currentStatus();
}
