// SPDX-License-Identifier: GPL-2.0-or-later
#include "audio-balance.hpp"

#include "leveler.hpp"
#include "log.hpp"

#include <obs-module.h>
#include <obs.hpp>
#include <util/platform.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <memory>
#include <mutex>
#include <vector>
#include <string_view>

namespace {

constexpr const char *kFilterId = "stream_tuner_audio_balance";
constexpr const char *kRole = "role";
constexpr const char *kGain = "gain"; // continues here after a restart of OBS

// Speech at -16 LUFS is a usual loudness for streams, with the rest clearly below.
constexpr Leveler::Settings kMicrophone{-16, 24, 30, -48, true};
constexpr Leveler::Settings kGame{-26, 20, 30, -55};
constexpr Leveler::Settings kMusic{-32, 20, 30, -55};

std::array<std::atomic<int>, 4> offsets{}; // by role

std::atomic<int> &offsetOf(AudioRole role)
{
	return offsets[std::clamp<size_t>(static_cast<size_t>(role), 0, offsets.size() - 1)];
}

Leveler::Settings settingsFor(AudioRole role)
{
	Leveler::Settings settings = role == AudioRole::Microphone ? kMicrophone
				     : role == AudioRole::Music    ? kMusic
								   : kGame;
	settings.target += offsetOf(role);
	return settings;
}

struct Filter {
	std::mutex mutex; // settings come from the UI thread, sound from an audio thread
	AudioRole role = AudioRole::Game;
	std::unique_ptr<Leveler> leveler;
	std::atomic<double> gain = 0;
	std::atomic<uint64_t> lastSound = 0;
};

void updateFilter(void *data, obs_data_t *settings)
{
	auto *const filter = static_cast<Filter *>(data);
	const auto role = static_cast<AudioRole>(obs_data_get_int(settings, kRole));
	std::lock_guard lock(filter->mutex);
	filter->role = role;
	if (filter->leveler)
		return;
	filter->leveler =
		std::make_unique<Leveler>(audio_output_get_sample_rate(obs_get_audio()), settingsFor(role));
	filter->leveler->startWith(obs_data_get_double(settings, kGain));
}

void saveFilter(void *data, obs_data_t *settings)
{
	obs_data_set_double(settings, kGain, static_cast<const Filter *>(data)->gain);
}

void *createFilter(obs_data_t *settings, obs_source_t *)
{
	auto filter = std::make_unique<Filter>();
	updateFilter(filter.get(), settings);
	return filter.release();
}

void destroyFilter(void *data)
{
	delete static_cast<Filter *>(data);
}

obs_audio_data *filterAudio(void *data, obs_audio_data *audio)
{
	auto *const filter = static_cast<Filter *>(data);
	std::array<float *, MAX_AV_PLANES> channels{};
	const size_t count = std::min(audio_output_get_channels(obs_get_audio()), channels.size());
	for (size_t c = 0; c < count; ++c)
		channels[c] = reinterpret_cast<float *>(audio->data[c]);

	const uint64_t now = os_gettime_ns();
	std::lock_guard lock(filter->mutex);
	filter->leveler->change(settingsFor(filter->role));
	filter->leveler->process(channels.data(), count, audio->frames);
	filter->gain = filter->leveler->gain();
	if (filter->leveler->active())
		filter->lastSound = now;
	return audio;
}

std::vector<OBSSource> findFilters(obs_source_t *source)
{
	std::vector<OBSSource> filters;
	obs_source_enum_filters(
		source,
		[](obs_source_t *, obs_source_t *filter, void *param) {
			const char *const id = obs_source_get_id(filter);
			if (id && std::string_view(id) == kFilterId)
				static_cast<std::vector<OBSSource> *>(param)->emplace_back(filter);
		},
		&filters);
	return filters;
}

OBSSource findFilter(obs_source_t *source)
{
	const std::vector<OBSSource> filters = findFilters(source);
	return filters.empty() ? OBSSource() : filters.front();
}

AudioRole roleOf(obs_source_t *filter)
{
	OBSDataAutoRelease settings = obs_source_get_settings(filter);
	return static_cast<AudioRole>(obs_data_get_int(settings, kRole));
}

std::string lowerCase(const char *text)
{
	std::string result = text ? text : "";
	std::transform(result.begin(), result.end(), result.begin(),
		       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return result;
}

bool containsAny(const std::string &text, std::initializer_list<const char *> words)
{
	return std::any_of(words.begin(), words.end(),
			   [&](const char *word) { return text.find(word) != std::string::npos; });
}

// Names first: mixers such as Voicemeeter or Sonar offer music and games as
// input devices, which otherwise mean a microphone.
AudioRole guessRole(obs_source_t *source)
{
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	const std::string_view id = obs_source_get_unversioned_id(source);
	const std::string text =
		lowerCase(obs_source_get_name(source)) + " " + lowerCase(obs_data_get_string(settings, "window"));
	if (containsAny(text, {"spotify", "music", "musik", "lofi", "lo-fi"}))
		return AudioRole::Music;
	if (containsAny(text, {"discord", "teamspeak", "chat", "alert", "stinger"}))
		return AudioRole::None;
	if (containsAny(text, {"game", "spiel", "desktop"}))
		return AudioRole::Game;
	if (containsAny(text, {"mic", "mik", "aux"}))
		return id == "wasapi_input_capture" ? AudioRole::Microphone : AudioRole::None;
	if (id == "wasapi_output_capture" || id == "wasapi_process_output_capture" || id == "game_capture")
		return AudioRole::Game;
	return AudioRole::None;
}

bool collectSource(void *param, obs_source_t *source)
{
	if (!(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
		return true;
	const OBSSource filter = findFilter(source);
	if (!filter && !obs_source_audio_active(source))
		return true; // could make sound, but is not set up to
	static_cast<std::vector<AudioSource> *>(param)->push_back({obs_source_get_uuid(source),
								    obs_source_get_name(source),
								    filter ? roleOf(filter) : AudioRole::None,
								    filter && obs_source_enabled(filter),
								    guessRole(source)});
	return true;
}

} // namespace

void registerAudioBalance()
{
	static obs_source_info info{};
	info.id = kFilterId;
	info.type = OBS_SOURCE_TYPE_FILTER;
	// Not in the list of filters to add: the settings window does that.
	info.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_CAP_DISABLED;
	info.get_name = [](void *) { return obs_module_text("Audio.Filter"); };
	info.create = createFilter;
	info.destroy = destroyFilter;
	info.update = updateFilter;
	info.filter_audio = filterAudio;
	info.save = saveFilter;
	obs_register_source(&info);
}

std::vector<AudioSource> listAudioSources()
{
	std::vector<AudioSource> sources;
	obs_enum_sources(collectSource, &sources);
	return sources;
}

void setAudioRole(const std::string &uuid, AudioRole role, bool balanced)
{
	OBSSourceAutoRelease source = obs_get_source_by_uuid(uuid.c_str());
	if (!source)
		return;
	// Pasting filters in OBS can leave more than one.
	const std::vector<OBSSource> filters = findFilters(source);
	for (size_t i = role == AudioRole::None ? 0 : 1; i < filters.size(); ++i)
		obs_source_filter_remove(source, filters[i]);
	if (role == AudioRole::None)
		return;

	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_int(settings, kRole, static_cast<int>(role));
	OBSSource filter = filters.empty() ? OBSSource() : filters.front();
	if (filter) {
		obs_source_update(filter, settings);
	} else {
		if (!balanced)
			return;
		OBSSourceAutoRelease created =
			obs_source_create(kFilterId, obs_module_text("Audio.Filter"), settings, nullptr);
		filter = created.Get();
		obs_source_filter_add(source, filter);
	}
	obs_source_set_enabled(filter, balanced);
	obs_source_filter_set_index(source, filter, 0); // runs last, after noise suppression and the like
	LOG(LOG_INFO, "Sound of '%s': %s, balance %s", obs_source_get_name(source),
	    role == AudioRole::Microphone ? "microphone"
	    : role == AudioRole::Music    ? "music"
					  : "game",
	    balanced ? "on" : "off");
}

void setAudioOffset(AudioRole role, int offset)
{
	offsetOf(role) = offset;
}

void resetFader(const std::string &uuid)
{
	OBSSourceAutoRelease source = obs_get_source_by_uuid(uuid.c_str());
	if (source)
		obs_source_set_volume(source, 1);
}

AudioState audioState(const std::string &uuid)
{
	OBSSourceAutoRelease source = obs_get_source_by_uuid(uuid.c_str());
	if (!source)
		return {};
	AudioState state;
	state.fader = obs_mul_to_db(obs_source_get_volume(source));
	if (const OBSSource filter = findFilter(source); filter && obs_source_enabled(filter)) {
		const auto *const data = static_cast<const Filter *>(obs_obj_get_data(filter));
		state.audible = os_gettime_ns() - data->lastSound < 1'000'000'000;
		state.gain = data->gain;
	}
	return state;
}
