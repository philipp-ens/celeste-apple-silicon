// FMOD Studio 1.10 -> 2.x compatibility shim for Celeste (arm64 macOS).
//
// Celeste.exe carries C# bindings for FMOD Studio 1.10.20, which was never
// released for Apple Silicon. The launcher maps the "fmodstudio" library to
// this shim. The shim re-exports the real FMOD Studio 2.x library that sits
// next to it, so every function whose name and signature are unchanged
// resolves straight through, and it overrides the few 1.10 entry points
// Celeste uses that were renamed, removed, or changed signature in 2.x.
//
// This file contains no FMOD code and needs no FMOD headers. The FMOD version
// to announce to FMOD_Studio_System_Create is read from fmod-version.txt next
// to the shim (written by the converter from the user's FMOD download).
#include <dlfcn.h>
#include <libgen.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __attribute__((visibility("default")))

typedef int FMOD_RESULT; // FMOD_OK == 0
typedef int FMOD_BOOL;
typedef struct { float x, y, z; } FMOD_VECTOR;
typedef struct { FMOD_VECTOR position, velocity, forward, up; } FMOD_3D_ATTRIBUTES;

static void *real_studio;
static char shim_dir[PATH_MAX];

static void locate(void) {
    if (shim_dir[0]) return;
    Dl_info info;
    char tmp[PATH_MAX];
    if (!dladdr((void *)&locate, &info) || !info.dli_fname) {
        fprintf(stderr, "[fmodcompat] cannot locate the shim on disk\n");
        abort();
    }
    snprintf(tmp, sizeof(tmp), "%s", info.dli_fname);
    snprintf(shim_dir, sizeof(shim_dir), "%s", dirname(tmp));
}

static void *real(const char *name) {
    if (!real_studio) {
        char path[PATH_MAX];
        locate();
        snprintf(path, sizeof(path), "%s/libfmodstudio.dylib", shim_dir);
        real_studio = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (!real_studio) {
            fprintf(stderr, "[fmodcompat] cannot load %s: %s\n", path, dlerror());
            abort();
        }
    }
    return dlsym(real_studio, name);
}

static void *require(const char *name) {
    void *fn = real(name);
    if (!fn) {
        fprintf(stderr, "[fmodcompat] FMOD Studio library has no %s\n", name);
        abort();
    }
    return fn;
}

static unsigned int fmod_version(void) {
    char path[PATH_MAX], line[64];
    unsigned int version = 0;
    locate();
    snprintf(path, sizeof(path), "%s/fmod-version.txt", shim_dir);
    FILE *f = fopen(path, "r");
    if (f) {
        if (fgets(line, sizeof(line), f)) version = (unsigned int)strtoul(line, NULL, 16);
        fclose(f);
    }
    if (!version) {
        fprintf(stderr, "[fmodcompat] cannot read the FMOD version from %s\n", path);
        abort();
    }
    return version;
}

// 1.10 passes its own header version (0x00011014), which 2.x rejects.
EXPORT FMOD_RESULT FMOD_Studio_System_Create(void **system, unsigned int headerversion) {
    (void)headerversion;
    static FMOD_RESULT (*fn)(void **, unsigned int);
    if (!fn) fn = require("FMOD_Studio_System_Create");
    FMOD_RESULT result = fn(system, fmod_version());
    if (result != 0) {
        fprintf(stderr, "[fmodcompat] FMOD_Studio_System_Create failed: %d\n", result);
    }
    return result;
}

// Renamed to GetCoreSystem in 2.00.
EXPORT FMOD_RESULT FMOD_Studio_System_GetLowLevelSystem(void *system, void **core) {
    static FMOD_RESULT (*fn)(void *, void **);
    if (!fn) fn = require("FMOD_Studio_System_GetCoreSystem");
    return fn(system, core);
}

// 2.x added a fourth argument (attenuation position); NULL keeps 1.10 behaviour.
EXPORT FMOD_RESULT FMOD_Studio_System_SetListenerAttributes(void *system, int listener,
                                                            const FMOD_3D_ATTRIBUTES *attributes) {
    static FMOD_RESULT (*fn)(void *, int, const FMOD_3D_ATTRIBUTES *, const FMOD_VECTOR *);
    if (!fn) fn = require("FMOD_Studio_System_SetListenerAttributes");
    return fn(system, listener, attributes, NULL);
}

EXPORT FMOD_RESULT FMOD_Studio_System_GetListenerAttributes(void *system, int listener,
                                                            FMOD_3D_ATTRIBUTES *attributes) {
    static FMOD_RESULT (*fn)(void *, int, FMOD_3D_ATTRIBUTES *, FMOD_VECTOR *);
    if (!fn) fn = require("FMOD_Studio_System_GetListenerAttributes");
    return fn(system, listener, attributes, NULL);
}

// Parameter access by name was renamed and gained an "ignore seek speed" flag.
EXPORT FMOD_RESULT FMOD_Studio_EventInstance_SetParameterValue(void *event, const char *name,
                                                               float value) {
    static FMOD_RESULT (*fn)(void *, const char *, float, FMOD_BOOL);
    if (!fn) fn = require("FMOD_Studio_EventInstance_SetParameterByName");
    return fn(event, name, value, 0);
}

EXPORT FMOD_RESULT FMOD_Studio_EventInstance_GetParameterValue(void *event, const char *name,
                                                               float *value, float *finalvalue) {
    static FMOD_RESULT (*fn)(void *, const char *, float *, float *);
    if (!fn) fn = require("FMOD_Studio_EventInstance_GetParameterByName");
    return fn(event, name, value, finalvalue);
}

// Cues became sustain points / key off in 2.02; 2.00 and 2.01 still have TriggerCue.
EXPORT FMOD_RESULT FMOD_Studio_EventInstance_TriggerCue(void *event) {
    static FMOD_RESULT (*fn)(void *);
    if (!fn) fn = real("FMOD_Studio_EventInstance_KeyOff");
    if (!fn) fn = require("FMOD_Studio_EventInstance_TriggerCue");
    return fn(event);
}

EXPORT FMOD_RESULT FMOD_Studio_EventDescription_HasCue(void *description, FMOD_BOOL *cue) {
    static FMOD_RESULT (*fn)(void *, FMOD_BOOL *);
    if (!fn) fn = real("FMOD_Studio_EventDescription_HasSustainPoint");
    if (!fn) fn = real("FMOD_Studio_EventDescription_HasSustainPoints");
    if (!fn) fn = require("FMOD_Studio_EventDescription_HasCue");
    return fn(description, cue);
}

// --- Music fade-out --------------------------------------------------------
//
// FMOD 2.x ignores the fade-out on some of Celeste's music events (the B-side
// remixes, the cassette tracks and the credits; these depend on content in
// sfx.bank). Stopped with FMOD_STUDIO_STOP_ALLOWFADEOUT they stay in the
// STOPPING state and keep playing at full volume forever, so restarting a
// B-side chapter layers a new copy of the music on top of the old one.
// FMOD 1.10 fades them out and stops them. For those events the shim does the
// fade itself, over the time FMOD 1.10 takes, and then stops them immediately.

#include <pthread.h>
#include <time.h>

typedef struct {
    const char *path;   // exact path, or prefix ending in '/'
    double seconds;     // FMOD 1.10 time from stop to gone
} FadeRule;

static const FadeRule FADE_RULES[] = {
    {"event:/music/remix/07_summit", 3.05},
    {"event:/music/remix/", 1.05},
    {"event:/music/cassette/", 5.05},
    {"event:/music/menu/credits", 5.05},
};

typedef struct {
    void *inst;
    double start;
    double seconds;
} Fade;

#define MAX_FADES 64
static Fade fades[MAX_FADES];
static pthread_mutex_t fades_lock = PTHREAD_MUTEX_INITIALIZER;

static double monotonic_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static double fade_seconds_for(void *inst) {
    static FMOD_RESULT (*get_desc)(void *, void **);
    static FMOD_RESULT (*get_path)(void *, char *, int, int *);
    if (!get_desc) get_desc = require("FMOD_Studio_EventInstance_GetDescription");
    if (!get_path) get_path = require("FMOD_Studio_EventDescription_GetPath");
    void *desc = NULL;
    char path[256];
    int len = 0;
    if (get_desc(inst, &desc) != 0 || get_path(desc, path, sizeof(path), &len) != 0) return 0;
    for (size_t i = 0; i < sizeof(FADE_RULES) / sizeof(FADE_RULES[0]); i++) {
        const char *rule = FADE_RULES[i].path;
        size_t n = strlen(rule);
        int prefix = rule[n - 1] == '/';
        if (prefix ? strncmp(path, rule, n) == 0 : strcmp(path, rule) == 0) return FADE_RULES[i].seconds;
    }
    return 0;
}

EXPORT FMOD_RESULT FMOD_Studio_EventInstance_Stop(void *event, int mode) {
    static FMOD_RESULT (*fn)(void *, int);
    if (!fn) fn = require("FMOD_Studio_EventInstance_Stop");
    FMOD_RESULT result = fn(event, mode);
    if (result != 0 || mode != 0 /* FMOD_STUDIO_STOP_ALLOWFADEOUT */) return result;
    double seconds = fade_seconds_for(event);
    if (seconds <= 0) return result;
    pthread_mutex_lock(&fades_lock);
    Fade *slot = NULL;
    int already_fading = 0;
    for (int i = 0; i < MAX_FADES; i++) {
        if (fades[i].inst == event) already_fading = 1;
        if (!slot && !fades[i].inst) slot = &fades[i];
    }
    if (slot && !already_fading) {
        slot->inst = event;
        slot->start = monotonic_seconds();
        slot->seconds = seconds;
    }
    pthread_mutex_unlock(&fades_lock);
    return result;
}

// The game calls this once per frame; advance the fades here.
EXPORT FMOD_RESULT FMOD_Studio_System_Update(void *system) {
    static FMOD_RESULT (*update)(void *);
    static FMOD_RESULT (*get_state)(void *, int *);
    static FMOD_RESULT (*set_volume)(void *, float);
    static FMOD_RESULT (*stop)(void *, int);
    if (!update) update = require("FMOD_Studio_System_Update");
    if (!get_state) get_state = require("FMOD_Studio_EventInstance_GetPlaybackState");
    if (!set_volume) set_volume = require("FMOD_Studio_EventInstance_SetVolume");
    if (!stop) stop = require("FMOD_Studio_EventInstance_Stop");

    pthread_mutex_lock(&fades_lock);
    double now = monotonic_seconds();
    for (int i = 0; i < MAX_FADES; i++) {
        Fade *f = &fades[i];
        if (!f->inst) continue;
        int state;
        if (get_state(f->inst, &state) != 0) { f->inst = NULL; continue; } // already gone
        double progress = (now - f->start) / f->seconds;
        if (progress >= 1) {
            stop(f->inst, 1 /* FMOD_STUDIO_STOP_IMMEDIATE */);
            f->inst = NULL;
        } else {
            // Quadratic: drops quickly like the original fade, then tails off.
            double v = 1 - progress;
            set_volume(f->inst, (float)(v * v));
        }
    }
    pthread_mutex_unlock(&fades_lock);
    return update(system);
}
