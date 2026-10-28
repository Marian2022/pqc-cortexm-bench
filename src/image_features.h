/*******************************************************************************
 * File name:   image_features.h
 *
 * Description: What this firmware image contains, as PQC_FEATURE_<X> = 0 or 1.
 *
 *              The values are NOT decided here. images.json lists each image's
 *              features, and the top-level CMakeLists turns that into a
 *              compile definition for every feature, set or not. This header
 *              only refuses to compile if that step was skipped, so a missing
 *              definition is an error rather than a silently disabled block.
 *
 *              Use #if, never #ifdef: under -Wundef a typo is a compile error.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/
#ifndef COMPARE_PQC_IMAGE_FEATURES_H_
#define COMPARE_PQC_IMAGE_FEATURES_H_

/************************ Defines *********************************************/

#if !defined(PQC_FEATURE_PQM4) || !defined(PQC_FEATURE_WOLF) || !defined(PQC_FEATURE_CLASSIC) || \
      !defined(PQC_FEATURE_NET) || !defined(PQC_FEATURE_KAT) || !defined(PQC_FEATURE_LEDS) ||    \
      !defined(PQC_FEATURE_HANDSHAKE) || !defined(PQC_IMAGE_NAME)
#error "PQC_FEATURE_* / PQC_IMAGE_NAME come from images.json via the top-level CMakeLists - build with -DIMAGE=<name>"
#endif

/* Any crypto provider: these images also carry the RNG cost rows. */
#if PQC_FEATURE_PQM4 || PQC_FEATURE_WOLF || PQC_FEATURE_CLASSIC || PQC_FEATURE_HANDSHAKE
#define PQC_FEATURE_ANY_CRYPTO 1
#else
#define PQC_FEATURE_ANY_CRYPTO 0
#endif

#endif /* COMPARE_PQC_IMAGE_FEATURES_H_ */
