#include "turbo_timing.h"
/* The environment callback.
 *
 * Scope comes from measurement, not guesswork. The env-inventory spike ran six
 * cores through a full lifecycle: of libretro's 77 environment commands, 34
 * appear, ~17 need real answers, 17 are declined by every core with nothing
 * breaking, and 43 never appear at all.
 *
 * Declining is a legitimate answer and cores handle it. Everything not listed
 * here returns false deliberately.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <limits.h>
#include <time.h>
#include <unistd.h>

#include "cheevos.h"
#include "cheats.h"
#include "diatom.h"

#define MASK(x) ((x) & 0xffff)   /* experimental commands carry 0x10000 */

static void capture_descriptors(const struct retro_input_descriptor *d);

static diatom_policy    *g_policy;
static diatom_port_caps *g_caps;
static bool              g_geometry_dirty;
static int               g_new_w, g_new_h;
static double            g_new_aspect;
static uint32_t          g_suppress;
static uint32_t          g_quick_suppress;

static uint32_t visible_buttons(void)
{
    uint32_t raw = diatom_port_input_state();
    return raw & ~(g_suppress | g_quick_suppress);
}

void diatom_env_suppress(uint32_t mask)
{
	g_suppress = mask;
}

bool diatom_env_geometry_changed(void)
{
	bool v = g_geometry_dirty;
	g_geometry_dirty = false;
	return v;
}

/* What the core changed it TO. Only meaningful straight after
 * diatom_env_geometry_changed() returned true. */
bool diatom_env_new_geometry(int *w, int *h, double *aspect)
{
	if (g_new_w <= 0 || g_new_h <= 0) return false;
	*w = g_new_w;
	*h = g_new_h;
	*aspect = g_new_aspect > 0.0 ? g_new_aspect
	                             : (double)g_new_w / (double)g_new_h;
	return true;
}

/* Raised once the game is running. Cores are free to be as chatty as they like
 * at DEBUG/INFO and some are extravagant: mGBA logs EVERY DMA transfer at info,
 * measured at 5.2 lines per frame on Ninja Five-0.
 *
 * That is not a tidiness problem. Under the launcher the host's stdout is a
 * file on the SD card, and the cost of writing it wrecks the frame budget.
 * Measured 2026-08-28, same ROM, same display mode, only the destination
 * changed:
 *
 *   output discarded    59.73 fps    0 resyncs   0 dropped   queue min 445
 *   output to the card  43.18 fps   68 resyncs  24 dropped   queue min   0
 *
 * A queue minimum of zero is a real underrun, which is an audible gap, and it
 * was reported as the game and its audio stuttering badly. Standalone testing
 * never saw it because a pipe is cheap and an SD card is not.
 *
 * Load-time INFO is kept - that is where a core announces its version, which is
 * worth having in a log. Only the per-frame flood is dropped, and
 * DIATOM_CORE_LOG=1 keeps everything for anyone debugging a core.
 *
 * WARN and ERROR still go through, but each only the first time while a game
 * runs. Warnings were assumed rare, and a game can make one every frame:
 * Apotris writes to cartridge hardware mGBA doesn't give it, and mGBA warned
 * twice a frame, 2,120 pairs in 2,119 frames, measured 2026-10-27 on the
 * Pixel 2 - 4.4 MB of log in four minutes, the card write above in every
 * frame. A repeat is counted instead, and the counts are said at exit
 * (diatom_env_core_log_summary). */
static bool g_core_log_quiet;

/* The warnings said so far this game. Sixteen distinct ones is far more than
 * any game has needed; past that they are only counted, so a core whose
 * messages differ every time still can't write a line a frame. */
#define WARN_SLOTS 16
static struct { char text[160]; unsigned long repeats; } g_warned[WARN_SLOTS];
static int           g_warned_n;
static unsigned long g_warn_unlisted;

void diatom_env_core_log_quiet(bool quiet)
{
	static int forced = -1;
	if (forced < 0) {
		const char *e = getenv("DIATOM_CORE_LOG");
		forced = (e && *e && *e != '0') ? 1 : 0;
	}
	g_core_log_quiet = forced ? false : quiet;
	/* Raised at the start of every game, so each game's count starts empty */
	g_warned_n = 0;
	g_warn_unlisted = 0;
}

/* True when a warning should be written: the first of its kind this game. */
static bool warn_first(const char *text)
{
	int i;

	for (i = 0; i < g_warned_n; i++)
		if (!strncmp(g_warned[i].text, text, sizeof g_warned[i].text - 1)) {
			g_warned[i].repeats++;
			return false;
		}
	if (g_warned_n == WARN_SLOTS) {
		g_warn_unlisted++;
		return false;
	}
	snprintf(g_warned[g_warned_n].text, sizeof g_warned[g_warned_n].text, "%s", text);
	g_warned[g_warned_n].repeats = 0;
	g_warned_n++;
	return true;
}

void diatom_env_core_log_summary(void)
{
	int i;

	for (i = 0; i < g_warned_n; i++)
		if (g_warned[i].repeats)
			printf("diatom: core warning repeated %lu more time(s), not logged: %s\n",
			       g_warned[i].repeats, g_warned[i].text);
	if (g_warn_unlisted)
		printf("diatom: %lu more core warning(s) of other kinds, not logged\n",
		       g_warn_unlisted);
}

/* Fast forward draws one frame in several, and a core that renders in software
 * spends much of each frame drawing it: in a heavy GBA game at 2x to 4x, mGBA
 * reached 1.44x to 1.53x on the Pixel 2, measured 2026-10-27. A core can skip
 * the drawing and still run the game, but it has to be told which frames, and
 * the only way libretro gives a frontend to tell it is the audio buffer status
 * callback: a core's frameskip in "auto" skips a frame reported as about to
 * underrun. So Diatom reports "underrun" for a frame it won't show, and nothing
 * else: at 1x every frame is shown, so a core never skips one there, whatever
 * the audio is doing.
 *
 * GET_AUDIO_VIDEO_ENABLE, the call meant for this, does nothing for mGBA: its
 * libretro core never asks. */
static retro_audio_buffer_status_callback_t g_frame_status;

bool diatom_env_frame_skippable(void)
{
	return g_frame_status != NULL;
}

void diatom_env_frame_shown(bool shown)
{
	/* Full when shown, empty when not, so a frameskip by threshold
	 * ("auto_threshold") answers the same as "auto" */
	if (g_frame_status) g_frame_status(true, shown ? 100 : 0, !shown);
}

static void core_log(enum retro_log_level level, const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	diatom_log_level l = level >= RETRO_LOG_ERROR ? DIATOM_LOG_ERROR
	                   : level >= RETRO_LOG_WARN  ? DIATOM_LOG_WARN
	                   : DIATOM_LOG_INFO;

	if (g_core_log_quiet && level < RETRO_LOG_WARN) return;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);

	buf[strcspn(buf, "\n")] = '\0';
	if (!buf[0]) return;
	if (g_core_log_quiet && !warn_first(buf)) return;
	diatom_port_log(l, buf);
}

/* ---- discs (ChaOS) --------------------------------------------------------
 *
 * A game on more than one disc - Final Fantasy VII's three - is loaded as an
 * .m3u listing them, and the core hands over its disc tray: how many images,
 * which is in, and a way to open the tray, change the disc and close it. Taken
 * in either form, the old one without labels as well. The launcher's Disc row
 * asks for it with DISC and changes it with SETDISC. */
static struct retro_disk_control_ext_callback g_disk;
static bool g_disk_set;
static long long g_disc_closed_ms;   /* when a disc last went in, for settle */

static long long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int diatom_env_disc_count(void)
{
	return g_disk_set && g_disk.get_num_images ? (int)g_disk.get_num_images() : 0;
}

int diatom_env_disc_index(void)
{
	return g_disk_set && g_disk.get_image_index ? (int)g_disk.get_image_index() : -1;
}

bool diatom_env_disc_label(int i, char *out, size_t n)
{
	out[0] = '\0';
	if (!g_disk_set || !g_disk.get_image_label) return false;
	return g_disk.get_image_label((unsigned)i, out, n) && out[0];
}

bool diatom_env_disc_set(int i)
{
	int n = diatom_env_disc_count();

	if (n <= 0 || i < 0 || i >= n || !g_disk.set_eject_state || !g_disk.set_image_index)
		return false;
	if (i == diatom_env_disc_index()) return true;
	/* Open, change, close: what the disc tray does, and the only order a
	 * core takes a new image in */
	if (!g_disk.set_eject_state(true)) return false;
	if (!g_disk.set_image_index((unsigned)i)) {
		g_disk.set_eject_state(false);
		return false;
	}
	if (!g_disk.set_eject_state(false)) return false;
	g_disc_closed_ms = now_ms();
	return true;
}

/* ChaOS: a closed tray isn't closed at once. PCSX ReARMed reports the lid
 * open for up to 2 seconds of wall-clock time after it closes, as a real
 * drive spins up; a console reset inside that window boots with the lid
 * open, and the BIOS goes to its CD player and memory card screen instead of
 * the game (Restart With This Disc, 2.6.1). A reset waits it out. */
void diatom_env_disc_settle(void)
{
	long long left;

	if (!g_disc_closed_ms) return;
	left = 3000 - (now_ms() - g_disc_closed_ms);
	if (left > 0) usleep((useconds_t)left * 1000);
	g_disc_closed_ms = 0;
}

/* ChaOS: the disc a state was saved with, put in before the game loads.
 * Loading a disc-2 state into a game started on disc 1 makes the core change
 * discs as it restores, which opens the lid for 2 seconds just as the game
 * wakes: games hang on it, black (2.6.1). Told before retro_load_game, the
 * core starts on that disc, and the restore has nothing to change. The path
 * has to be the core's own for that disc, built as PCSX ReARMed builds it
 * from the .m3u: the entry as written when it is absolute, else beside the
 * playlist. */
static int g_disc_want = -1;

void diatom_env_disc_want(int index) { g_disc_want = index; }

void diatom_env_disc_initial(const char *rom_path)
{
	char line[1024], path[PATH_MAX], dir[PATH_MAX], *slash;
	const char *ext;
	FILE *f;
	int k = 0, want = g_disc_want;

	g_disc_want = -1;
	if (want <= 0 || !rom_path || !g_disk_set || !g_disk.set_initial_image) return;
	ext = strrchr(rom_path, '.');
	if (!ext || strcasecmp(ext, ".m3u")) return;
	snprintf(dir, sizeof dir, "%s", rom_path);
	slash = strrchr(dir, '/');
	if (slash) *slash = '\0'; else snprintf(dir, sizeof dir, ".");
	if (!(f = fopen(rom_path, "r"))) return;
	while (fgets(line, sizeof line, f)) {
		if (line[0] == '#') continue;
		line[strcspn(line, "\r\n")] = '\0';
		if (!line[0]) continue;
		if (k++ != want) continue;
		if (line[0] == '/' || line[0] == '\\' ||
		    (line[1] == ':' && (line[2] == '/' || line[2] == '\\')))
			snprintf(path, sizeof path, "%s", line);
		else
			snprintf(path, sizeof path, "%s/%s", dir, line);
		if (g_disk.set_initial_image((unsigned)want, path))
			printf("diatom: starting on disc %d for the state\n", want + 1);
		break;
	}
	fclose(f);
}

static bool env_cb(unsigned cmd, void *data)
{
	switch (MASK(cmd)) {

	/* ---- video ---------------------------------------------------------- */
	case MASK(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT): {
		enum retro_pixel_format f = *(const enum retro_pixel_format *)data;
		if (f == RETRO_PIXEL_FORMAT_RGB565)
			g_policy->pixfmt = DIATOM_PIX_RGB565;
		else if (f == RETRO_PIXEL_FORMAT_XRGB8888)
			g_policy->pixfmt = DIATOM_PIX_XRGB8888;
		else
			return false;              /* 0RGB1555 refused */
		g_policy->pixfmt_set = true;
		return true;
	}
	case MASK(RETRO_ENVIRONMENT_SET_GEOMETRY):
	case MASK(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO): {
		/* The new geometry is CARRIED now, not just flagged.
		 *
		 * The rect was locked from load-time geometry on the theory that a
		 * mid-run change is a hires excursion. Measured 2026-08-26, that is
		 * false for Genesis: genesis_plus_gx reports 256x192 at load and
		 * switches to 320x224 at frame 1 (Phantasy Star IV) or 29 (Herzog
		 * Zwei), then stays there. The load-time value is a boot artifact and
		 * the caller cannot tell without seeing what replaced it. */
		const struct retro_game_geometry *g = data;

		if (MASK(cmd) == MASK(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO) && data)
			g = &((const struct retro_system_av_info *)data)->geometry;
		if (g && g->base_width && g->base_height) {
			g_new_w      = (int)g->base_width;
			g_new_h      = (int)g->base_height;
			g_new_aspect = (double)g->aspect_ratio;
		}
		g_geometry_dirty = true;
		return true;
	}
	case MASK(RETRO_ENVIRONMENT_GET_CAN_DUPE):
		*(bool *)data = true;
		return true;
	case MASK(RETRO_ENVIRONMENT_SET_ROTATION):
		/* Declined by default - the port already owns panel rotation, and
		 * honoring this would mean rotation twice over. Logged so we find out
		 * if the assumption is wrong. */
		diatom_port_log(DIATOM_LOG_INFO, "core asked for SET_ROTATION; declined");
		return false;

	/* ---- audio ---------------------------------------------------------- */
	case MASK(RETRO_ENVIRONMENT_GET_TARGET_SAMPLE_RATE):
		/* A lever the spike turned up: a core that asks can generate at the
		 * device rate natively and skip resampling entirely. */
		*(unsigned *)data = (unsigned)g_caps->audio_rate;
		return true;
	case MASK(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE):
		*(int *)data = 3;              /* both enabled; asked every frame */
		return true;
	case MASK(RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK): {
		/* Not for the audio: it is how a core's frameskip learns which frames
		 * to skip. See diatom_env_frame_shown. NULL takes it back. */
		const struct retro_audio_buffer_status_callback *cb = data;
		g_frame_status = cb ? cb->callback : NULL;
		return true;
	}

	/* ---- paths - supplied by the host, never by the port ----------------- */
	case MASK(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY):
		*(const char **)data = g_policy->system_dir;
		return g_policy->system_dir != NULL;
	case MASK(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY):
		*(const char **)data = g_policy->save_dir;
		return g_policy->save_dir != NULL;

	/* ---- core options ---------------------------------------------------- */
	case MASK(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION):
		*(unsigned *)data = 2;
		return true;
	case MASK(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL):
		/* The path all six measured cores actually use. `us` is the English
		 * set; `local` is a translation of the same keys, so the values we
		 * serve are identical either way. */
		if (data) {
			const struct retro_core_options_v2_intl *in = data;
			diatom_options_define_v2(in->us ? in->us : in->local);
		}
		return true;
	case MASK(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2):
		diatom_options_define_v2(data);
		return true;
	case MASK(RETRO_ENVIRONMENT_SET_CORE_OPTIONS):
	case MASK(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL):
		/* v1 carries retro_core_option_definition, which differs from v2 only
		 * by the category fields we do not use. Not built: no core in the
		 * matrix uses it, and untested code that silently mis-parses options
		 * is worse than a core falling back to its own defaults. */
		return true;
	case MASK(RETRO_ENVIRONMENT_SET_VARIABLES):
		diatom_options_define_vars(data);
		return true;
	case MASK(RETRO_ENVIRONMENT_GET_VARIABLE): {
		struct retro_variable *v = data;
		if (!v) return false;
		v->value = diatom_options_get(v->key);
		/* Returning false means "no value set", which tells the core to keep
		 * its own default. That is the right answer for an unknown key. */
		return v->value != NULL;
	}
	case MASK(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE):
		/* Every frame, all six cores. Must stay this cheap. */
		*(bool *)data = diatom_options_take_update();
		return true;

	case MASK(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS):
		/* "B = Jump" for this game, offered free on every load. Kept rather
		 * than discarded because it is what makes a remap screen readable:
		 * without it a launcher can only offer `B -> ?`. */
		capture_descriptors((const struct retro_input_descriptor *)data);
		return true;

	/* ---- accepted and ignored ------------------------------------------- */
	case MASK(RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL):
	case MASK(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO):
		return true;

	/* ---- kept for achievements ------------------------------------------- */
	/* Both were in the ignore list above until 2026-08-29. The map in
	 * particular had to be captured rather than noted: the header says the
	 * frontend must keep its own copy, because the core's is valid only for
	 * the duration of this call. */
	case MASK(RETRO_ENVIRONMENT_SET_MEMORY_MAPS):
		diatom_cheevos_note_map(data);
		diatom_cheats_note_map(data);   /* ChaOS */
		return true;
	case MASK(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS):
		diatom_cheevos_note_support(data ? *(const bool *)data : true);
		return true;

	case MASK(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME):
		/* Recorded rather than ignored: such a core is loaded with
		 * retro_load_game(NULL), and passing it a path instead fails. */
		g_policy->supports_no_game = data ? *(const bool *)data : true;
		return true;

	/* ---- misc ------------------------------------------------------------ */
	case MASK(RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION):
		if (data) *(unsigned *)data = 1;
		return true;
	case MASK(RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE):
		memset(&g_disk, 0, sizeof g_disk);
		if (data) g_disk = *(const struct retro_disk_control_ext_callback *)data;
		g_disk_set = data != NULL;
		return true;
	case MASK(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE): {
		/* The first form: the same tray without labels */
		const struct retro_disk_control_callback *d = data;
		memset(&g_disk, 0, sizeof g_disk);
		if (d) {
			g_disk.set_eject_state = d->set_eject_state;
			g_disk.get_eject_state = d->get_eject_state;
			g_disk.get_image_index = d->get_image_index;
			g_disk.set_image_index = d->set_image_index;
			g_disk.get_num_images  = d->get_num_images;
			g_disk.replace_image_index = d->replace_image_index;
			g_disk.add_image_index = d->add_image_index;
		}
		g_disk_set = d != NULL;
		return true;
	}
	case MASK(RETRO_ENVIRONMENT_GET_LOG_INTERFACE):
		((struct retro_log_callback *)data)->log = core_log;
		return true;
	case MASK(RETRO_ENVIRONMENT_GET_LANGUAGE):
		*(unsigned *)data = RETRO_LANGUAGE_ENGLISH;
		return true;

	default:
		/* Declined on purpose. The 17 commands cores ask for and shrug off
		 * when refused are listed in the spike; anything new lands here too. */
		return false;
	}
}

/* Defined down with the map, which is the state it exists to advance. */
static void turbo_tick(void);

static void cb_input_poll(void)
{
	diatom_port_input_poll();
	/* Update before the core reads input, including during fast-forward. */
	uint32_t raw = diatom_port_input_state();
	if (raw & DIATOM_BIT(DIATOM_BTN_MENU))
		g_quick_suppress = DIATOM_BIT(DIATOM_BTN_L1) | DIATOM_BIT(DIATOM_BTN_R1);
	else
		g_quick_suppress &= raw;
	turbo_tick();
}

/* Canonical button names. The protocol speaks these, never retropad numbers,
 * so libretro's numbering stops at this file exactly as it stops at the port.
 * Order matches the enum. */
static const char *const button_names[DIATOM_BTN_COUNT] = {
	"up", "down", "left", "right", "a", "b", "x", "y",
	"l1", "r1", "l2", "r2", "select", "start", "menu",
	"f1", "f2"
};

/* Canonical Diatom buttons -> retropad. Near-identity by design; its purpose is
 * keeping libretro.h out of the port, not translation.
 *
 * No longer const: this is the ONE layer a remap touches, so there is one
 * implementation of remapping however many ports exist. It is data, and
 * `identity_map` below is what RUN resets it to. */
static int button_map[DIATOM_BTN_COUNT] = {
	[DIATOM_BTN_UP]     = RETRO_DEVICE_ID_JOYPAD_UP,
	[DIATOM_BTN_DOWN]   = RETRO_DEVICE_ID_JOYPAD_DOWN,
	[DIATOM_BTN_LEFT]   = RETRO_DEVICE_ID_JOYPAD_LEFT,
	[DIATOM_BTN_RIGHT]  = RETRO_DEVICE_ID_JOYPAD_RIGHT,
	[DIATOM_BTN_A]      = RETRO_DEVICE_ID_JOYPAD_A,
	[DIATOM_BTN_B]      = RETRO_DEVICE_ID_JOYPAD_B,
	[DIATOM_BTN_X]      = RETRO_DEVICE_ID_JOYPAD_X,
	[DIATOM_BTN_Y]      = RETRO_DEVICE_ID_JOYPAD_Y,
	[DIATOM_BTN_L1]     = RETRO_DEVICE_ID_JOYPAD_L,
	[DIATOM_BTN_R1]     = RETRO_DEVICE_ID_JOYPAD_R,
	[DIATOM_BTN_L2]     = RETRO_DEVICE_ID_JOYPAD_L2,
	[DIATOM_BTN_R2]     = RETRO_DEVICE_ID_JOYPAD_R2,
	[DIATOM_BTN_SELECT] = RETRO_DEVICE_ID_JOYPAD_SELECT,
	[DIATOM_BTN_START]  = RETRO_DEVICE_ID_JOYPAD_START,
	[DIATOM_BTN_MENU]   = -1,          /* Diatom's own; never reaches a core */
	[DIATOM_BTN_F1]     = -1,          /* ChaOS: rewind, Diatom's own */
	[DIATOM_BTN_F2]     = -1,          /* ChaOS: fast forward, Diatom's own */
};

static int identity_map[DIATOM_BTN_COUNT];
static bool g_map_saved;

/* Turbo. A pulse is a property of a BINDING, so this table is written and
 * reset in lockstep with button_map above and never on its own: two tables
 * that both answer "what does X do" would be free to disagree, and that class
 * of disagreement is why the state plane gives each item one owner.
 *
 * turbo_period[b] is half a cycle in FRAMES - `x:a~3` is three frames pressed,
 * three released - and 0 means an ordinary binding. Frames rather than
 * milliseconds because the core advances in frames, so the pulse is
 * deterministic, reproducible, and does not drift when the frame rate does.
 *
 * turbo_anchor[b] is the frame the source last went down. The phase is measured
 * from there rather than from an absolute counter so the first frame of a press
 * is always ON; anchored absolutely, half of all presses would open on an OFF
 * half-cycle and the button would feel like it had missed. */
static unsigned turbo_period[DIATOM_BTN_COUNT], turbo_release[DIATOM_BTN_COUNT];
static uint64_t turbo_anchor[DIATOM_BTN_COUNT];
static uint32_t turbo_prev;      /* held mask at the previous poll, for edges */

/* Advanced once per frame by cb_input_poll, which libretro guarantees is called
 * once per retro_run before any input_state query. That makes it exactly the
 * right clock for pulsing input, and means no frame number has to be plumbed in
 * from the host. */
static uint64_t g_input_frame;

/* Labels the core gave us, indexed by canonical button after resolving the
 * active map - so they track a remap for free and a launcher never has to. */
static char g_label[DIATOM_BTN_COUNT][64];
static char g_retro_label[16][64];   /* by retropad id, as the core sends them */

static void relabel(void)
{
	int b;

	for (b = 0; b < DIATOM_BTN_COUNT; b++) {
		int id = button_map[b];
		g_label[b][0] = '\0';
		if (id >= 0 && id < (int)(sizeof g_retro_label / sizeof g_retro_label[0]))
			snprintf(g_label[b], sizeof g_label[b], "%s", g_retro_label[id]);
	}
}

static void capture_descriptors(const struct retro_input_descriptor *d)
{
	memset(g_retro_label, 0, sizeof g_retro_label);
	/* Port 0 only. Multiple controller ports are not in scope (input is
	 * digital only; nothing here has asked for a second pad yet), and taking
	 * port 0's labels is right for the single-player case that does exist. */
	for (; d && d->description; d++)
		if (d->port == 0 && d->device == RETRO_DEVICE_JOYPAD &&
		    d->id < sizeof g_retro_label / sizeof g_retro_label[0])
			snprintf(g_retro_label[d->id], sizeof g_retro_label[d->id],
			         "%s", d->description);
	relabel();
}

static int button_by_name(const char *name)
{
	int b;

	for (b = 0; b < DIATOM_BTN_COUNT; b++)
		if (!strcmp(button_names[b], name)) return b;
	return -1;
}

static void ensure_identity(void)
{
	if (g_map_saved) return;                 /* what we shipped with IS identity */
	memcpy(identity_map, button_map, sizeof identity_map);
	g_map_saved = true;
}

/* One frame of pulse bookkeeping, from the one callback libretro promises is
 * called exactly once per retro_run and before any input_state query. Doing it
 * here rather than inside cb_input_state is the whole reason two buttons cannot
 * disagree about where in the cycle they are: that function runs several times
 * a frame, once per queried id. */
static void turbo_tick(void)
{
	uint32_t held;
	int b;

	g_input_frame++;
	held = visible_buttons();
	for (b = 0; b < DIATOM_BTN_COUNT; b++)
		if (turbo_period[b] &&
		    (held & DIATOM_BIT(b)) && !(turbo_prev & DIATOM_BIT(b)))
			turbo_anchor[b] = g_input_frame;
	turbo_prev = held;
}

/* RUN resets the map. Diatom is resident, so without this a table sent for one
 * game silently governs the next - a footgun that fires only on the games the
 * user did NOT configure, which is the worst possible place for it. */
void diatom_input_reset_map(void)
{
	g_quick_suppress = 0;
	ensure_identity();
	memcpy(button_map, identity_map, sizeof button_map);
	memset(turbo_period, 0, sizeof turbo_period);
	memset(turbo_release, 0, sizeof turbo_release);
	memset(turbo_anchor, 0, sizeof turbo_anchor);
	turbo_prev = 0;
	relabel();
}

/* `spec` is the state plane's whole-table form: `a:b,x:none`, or `identity`.
 * Applied whole or not at all - a half-applied map is unplayable in a way that
 * is hard to diagnose, so a single bad pair rejects the message. */
bool diatom_input_set_map(const char *spec)
{
	int next[DIATOM_BTN_COUNT];
	unsigned next_period[DIATOM_BTN_COUNT], next_release[DIATOM_BTN_COUNT];
	char buf[512], *save = NULL, *pair;

	ensure_identity();
	if (!spec || !*spec || !strcmp(spec, "identity")) {
		diatom_input_reset_map();
		return true;
	}

	/* Built beside the live table, never in it. Rejecting a bad pair after
	 * having already cleared the old map would be a silent third outcome:
	 * neither the requested map nor the one the launcher still believes in. */
	memcpy(next, identity_map, sizeof next);
	memset(next_period, 0, sizeof next_period);
	memset(next_release, 0, sizeof next_release);
	if (strlen(spec) >= sizeof buf) return false;
	snprintf(buf, sizeof buf, "%s", spec);

	for (pair = strtok_r(buf, ",", &save); pair; pair = strtok_r(NULL, ",", &save)) {
		char *colon = strchr(pair, ':'), *tilde;
		int from, to;
		unsigned period = 0, release = 0;

		if (!colon) return false;
		*colon = '\0';
		from = button_by_name(pair);
		/* MENU is unmappable BY CONSTRUCTION, not by policy. Refusing it on
		 * either side is the only place that rule can actually be enforced,
		 * and letting it through would let a user map away the button that
		 * opens the screen which would undo it. */
		if (from < 0 || from >= DIATOM_BTN_MENU) return false;

		/* The turbo pulse. Split the target from its period BEFORE naming the
		 * target, so `a~3` reads as the button `a` at period 3 rather than as a
		 * button nobody has - which is also exactly why a Diatom older than
		 * this rejects the whole map instead of misreading it. */
		tilde = strchr(colon + 1, '~');
		if (tilde) {
            *tilde = '\0';
            if (!turbo_parse(tilde + 1, &period, &release)) return false;
		}

		if (!strcmp(colon + 1, "none")) {
			/* A period against an unbound button would store a pulse nothing
			 * can emit and read back as a map the launcher never sent. */
			if (period) return false;
			next[from] = -1;
			next_period[from] = next_release[from] = 0;
			continue;
		}
		to = button_by_name(colon + 1);
		if (to < 0 || to >= DIATOM_BTN_MENU) return false;
		next[from] = identity_map[to];
		next_period[from] = period;
		next_release[from] = release;
	}

	memcpy(button_map, next, sizeof button_map);
	memcpy(turbo_period, next_period, sizeof turbo_period);
	memcpy(turbo_release, next_release, sizeof turbo_release);
	/* Say what landed. A map arrives once a launch, from a config file nobody
	 * looks at, and silence here cost an hour on 2026-08-31: a turbo that did
	 * nothing was indistinguishable from a map that never arrived, from one
	 * that was refused, and from a test rig that could not press the button.
	 * Options already log this way, for the same reason. */
	{
		char msg[560];
		snprintf(msg, sizeof msg, "map: %s", spec);
		diatom_port_log(DIATOM_LOG_INFO, msg);
	}
	/* Any pulse in flight was measured from a press of a binding that no longer
	 * exists. Clearing turbo_prev as well guarantees the next poll sees a held
	 * button as a fresh edge and re-anchors it. */
	memset(turbo_anchor, 0, sizeof turbo_anchor);
	turbo_prev = 0;
	relabel();
	return true;
}

void diatom_input_emit_map(void)
{
	char out[512];
	size_t n = 0;
	int b;

	/* Not optional. `identity_map` is zero until something saves it, and every
	 * canonical button then compares unequal to its own identity and reports
	 * `none` - so an idle Diatom, asked for its map before any game had run,
	 * answered that every button was unbound. Found on hardware 2026-08-26;
	 * the desktop test missed it because RUN saves identity on the way past. */
	ensure_identity();
	out[0] = '\0';
	for (b = 0; b < DIATOM_BTN_COUNT; b++) {
		const char *to = "none";
		int t;

		if (button_map[b] == identity_map[b] && !turbo_period[b]) continue;
		for (t = 0; t < DIATOM_BTN_COUNT; t++)
			if (button_map[b] >= 0 && identity_map[t] == button_map[b]) {
				to = button_names[t];
				break;
			}
		n += (size_t)snprintf(out + n, sizeof out - n, "%s%s:%s",
		                      n ? "," : "", button_names[b], to);
		/* Checked between the two writes, not only after: snprintf returns what
		 * it WOULD have written, so a second call with an already-overflowed n
		 * would underflow `sizeof out - n` and write past the buffer. */
		if (n >= sizeof out) break;
		if (turbo_period[b])
			n += (size_t)snprintf(out + n, sizeof out - n, "~%u",
			                      turbo_period[b]);
        if (n < sizeof out && turbo_period[b] && turbo_release[b] != turbo_period[b])
            n += (size_t)snprintf(out+n, sizeof out-n, "/%u", turbo_release[b]);
		if (n >= sizeof out) break;
	}
	diatom_proto_send("MAP\tmap=%s", out[0] ? out : "identity");
}

void diatom_input_emit_labels(void)
{
	int b, n = 0;

	for (b = 0; b < DIATOM_BTN_COUNT; b++)
		if (g_label[b][0]) n++;

	/* A button with no label is omitted and does not count. Many cores
	 * describe nothing at all, several describe only some buttons, and a
	 * button mapped to `none` has nothing to describe - one rule covers all
	 * three, and a launcher shows its own name for whatever is absent. */
	diatom_proto_send("INPUTS\tcount=%d", n);
	for (b = 0; b < DIATOM_BTN_COUNT; b++)
		if (g_label[b][0])
			diatom_proto_send("INPUT\tid=%s\tlabel=%s",
			                  button_names[b], g_label[b]);
}

static int16_t cb_input_state(unsigned port, unsigned device,
                              unsigned index, unsigned id)
{
	uint32_t state;
	int b;

	(void)index;
	if (port != 0 || device != RETRO_DEVICE_JOYPAD) return 0;

	state = visible_buttons();

	/* OR, not first-match. Under an identity map no two canonical buttons
	 * share a target so returning the first was always correct; remapping
	 * makes sharing legal, and `SETMAP map=x:b,y:b` must fire for either.
	 * Returning early would have silently dropped one of them.
	 *
	 * A pulse is applied PER SOURCE, inside this loop, before the OR has
	 * finished: holding A while a turbo-X also targets A must give a
	 * continuously held A rather than an interference pattern between the two.
	 * So a source in its OFF half-cycle keeps looking instead of returning 0.
	 */
	for (b = 0; b < DIATOM_BTN_COUNT; b++) {
		if (button_map[b] != (int)id || !(state & DIATOM_BIT(b))) continue;
		if (!turbo_period[b]) return 1;
		if (turbo_on(g_input_frame - turbo_anchor[b], turbo_period[b], turbo_release[b]))
			return 1;
	}
	return 0;
}

/* Video and audio callbacks live in main.c, which owns the frame buffer and
 * the pacing decision - the frame is consumed after retro_run returns, not
 * from inside the callback. */
extern void diatom_on_video(const void *data, unsigned w, unsigned h, size_t pitch);
extern void diatom_on_audio_batch_store(const int16_t *data, size_t frames);

static void cb_video(const void *data, unsigned w, unsigned h, size_t pitch)
{
	diatom_on_video(data, w, h, pitch);
}
static size_t cb_audio_batch(const int16_t *data, size_t frames)
{
	diatom_on_audio_batch_store(data, frames);
	return frames;
}
static void cb_audio_sample(int16_t l, int16_t r)
{
	int16_t f[2] = { l, r };
	diatom_on_audio_batch_store(f, 1);
}

/* THE PIXEL FORMAT IS THE ONE THING A CORE DOES NOT RE-DECLARE.
 *
 * A core announces it from retro_init, which runs ONCE for the life of the
 * process: Diatom keeps every core dlopen'd and never unloads it, so the
 * second game on a core skips straight to load_game. Everything else a core
 * says about itself it says again every load, which is why
 * diatom_cheevos_reset can simply throw the old answer away. The format is the
 * exception, and it is the one piece of that state which is process-global.
 *
 * So the format belongs to whichever core initialized LAST, and a core that
 * already spent its retro_init cannot take it back. Read off the device log
 * 2026-09-10, in play order:
 *
 *   retro_init mgba              declares RGB565, GBA correct
 *   retro_init mednafen_pce_fast declares RGB565, PC Engine correct
 *   retro_init fceumm            declares XRGB8888  <- everything flips here
 *   present 240x160 pitch 512    GBA now read 4 bytes to the pixel
 *
 * A 240 pixel row in a 512 byte buffer became a 128 pixel stride, so each row
 * pulled in the next one: every GBA and PC Engine game drew twice across the
 * screen in scrambled color, and stayed that way. genesis_plus_gx was
 * unaffected only because it initialized after the flip.
 *
 * Reported 2026-08-31 and unreproducible for ten days because it needs a
 * specific order - play a core, play a core that disagrees, go back to the
 * first. Nothing about it is rare once you know to do that. */
void diatom_env_pixfmt_begin(void)
{
	if (!g_policy) return;
	/* Back to the default rather than left on the last game's answer, so a
	 * core that has never declared one gets something documented instead of
	 * something inherited. libretro's own default is 0RGB1555, which Diatom
	 * refuses. */
	g_policy->pixfmt     = DIATOM_PIX_RGB565;
	g_policy->pixfmt_set = false;
}

void diatom_env_pixfmt_settle(diatom_core *c)
{
	if (!g_policy || !c) return;

	if (g_policy->pixfmt_set) {          /* it spoke: believe it, and record it */
		c->pixfmt       = g_policy->pixfmt;
		c->pixfmt_known = true;
	} else if (c->pixfmt_known) {        /* it did not: it has not changed its mind */
		g_policy->pixfmt = c->pixfmt;
	}
}

void diatom_env_bind(diatom_core *c, diatom_policy *p, diatom_port_caps *caps)
{
	g_policy = p;
	g_caps   = caps;
	/* The last core's, and never this one's: a core that wants it hands it
	 * over again as it loads the game (mGBA does, in retro_load_game). */
	g_frame_status = NULL;
	/* And the last core's disc tray (ChaOS) */
	memset(&g_disk, 0, sizeof g_disk);
	g_disk_set = false;

	/* Bind the option table BEFORE set_environment: a core declares its
	 * options from inside that call, and they must land in its own table. */
	diatom_options_bind(c);

	c->set_environment(env_cb);
	c->set_video_refresh(cb_video);
	c->set_audio_sample(cb_audio_sample);
	c->set_audio_sample_batch(cb_audio_batch);
	c->set_input_poll(cb_input_poll);
	c->set_input_state(cb_input_state);
}
