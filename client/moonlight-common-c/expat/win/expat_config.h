/* Phase Desk: expat_config.h for the Windows builds of the app.
 *
 * expat's own CMake build writes this file from expat_config.h.cmake. Phase Desk compiles
 * expat's source straight into the network library instead (see ../VERSION.txt and
 * ../../moonlight-common-c.pro), so the file is kept here by hand with the values that
 * build produces on Windows: little-endian (x64 and ARM64 both are), DTD, general entity
 * and namespace support on, 1024 bytes of context. Randomness comes from rand_s
 * (lib/random_rand_s.c), which needs no entry here.
 */
#ifndef EXPAT_CONFIG_H
#  define EXPAT_CONFIG_H 1

#  define BYTEORDER 1234
#  define XML_CONTEXT_BYTES 1024
#  define XML_DTD
#  define XML_GE 1
#  define XML_NS

#  ifdef _MSC_VER
#    define __func__ __FUNCTION__
#  endif

#endif // ndef EXPAT_CONFIG_H
