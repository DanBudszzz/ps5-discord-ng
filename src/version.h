#ifndef DNG_VERSION_H
#define DNG_VERSION_H

#define DNG_VERSION "26.12.3c-beta"

#ifndef DNG_BUILD_ID
#define DNG_BUILD_ID __DATE__ " " __TIME__
#endif

#ifndef DNG_GIT_SHA
#define DNG_GIT_SHA "dev"
#endif

#define DNG_VERSION_FULL DNG_VERSION " (" DNG_GIT_SHA ")"
#define DNG_LOG_PATH     "/data/discord-ng/discord-ng.log"

#endif
