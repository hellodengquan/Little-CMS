//---------------------------------------------------------------------------------
//
//  Little Color Management System
//  Copyright (c) 1998-2026 Marti Maria Saguer
//
// Permission is hereby granted, free of charge, to any person obtaining
// a copy of this software and associated documentation files (the "Software"),
// to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense,
// and/or sell copies of the Software, and to permit persons to whom the Software
// is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
// EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
// MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
// LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
// OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
// WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
//
//---------------------------------------------------------------------------------
//
//  Continuous adaptation preview for the absolute colorimetric intent.
//
//  A hard proof rendered with the absolute colorimetric intent has to emulate
//  the media white point of the source medium on the proofing medium. The way
//  the observer chromatically adapts between both illuminants is controlled by
//  the adaptation state d (see cmsSetAdaptationState()). Instead of evaluating a
//  single, fixed state, the functions below walk d continuously across [0..1]
//  and report the XYZ trajectory followed by the media white point and by a set
//  of neutral grays. Both endpoints (d = 0 and d = 1) are always reported, plus
//  the intermediate states, so the migration can be drawn as a continuous curve.
//

#include "lcms2_internal.h"


// Apply the absolute-intent matrix m to a single XYZ triple
static
void ApplyAbsoluteMatrix(const cmsMAT3* m, const cmsCIEXYZ* In, cmsCIEXYZ* Out)
{
    cmsVEC3 v, r;

    _cmsVEC3init(&v, In -> X, In -> Y, In -> Z);
    _cmsMAT3eval(&r, m, &v);

    Out -> X = r.n[VX];
    Out -> Y = r.n[VY];
    Out -> Z = r.n[VZ];
}


// Sample the adaptation interval [0..1] uniformly, making sure both endpoints
// and the middle of the range are always present.
static
cmsFloat64Number AdaptationAt(cmsUInt32Number i, cmsUInt32Number nPoints)
{
    if (nPoints <= 1) return 1.0;
    return (cmsFloat64Number) i / (cmsFloat64Number) (nPoints - 1);
}


// Evaluate the XYZ trajectories of the media white point and of the requested
// neutral grays while the observer adaptation state moves across [0..1].
cmsBool CMSEXPORT cmsEvalAbsoluteIntentPreview(cmsContext ContextID,
                                               cmsHPROFILE hInput,
                                               cmsHPROFILE hOutput,
                                               cmsUInt32Number nPoints,
                                               cmsCIEXYZ WhitePointTrajectory[],
                                               cmsUInt32Number nGrayLevels,
                                               const cmsFloat64Number GrayL[],
                                               cmsCIEXYZ GrayTrajectory[])
{
    cmsCIEXYZ WhitePointIn, WhitePointOut;
    cmsMAT3   ChromaticAdaptationMatrixIn, ChromaticAdaptationMatrixOut;
    cmsCIEXYZ WhiteInPCS;
    cmsCIEXYZ* GrayInPCS = NULL;
    cmsUInt32Number i, g;

    _cmsAssert(hInput != NULL);
    _cmsAssert(hOutput != NULL);

    if (nPoints < 2) {
        cmsSignalError(ContextID, cmsERROR_RANGE,
                       "cmsEvalAbsoluteIntentPreview: nPoints must be at least 2");
        return FALSE;
    }

    if ((nGrayLevels > 0 && GrayL == NULL) ||
        (nGrayLevels > 0 && GrayTrajectory == NULL)) {
        cmsSignalError(ContextID, cmsERROR_RANGE,
                       "cmsEvalAbsoluteIntentPreview: gray levels and gray trajectory must be provided together");
        return FALSE;
    }

    // Gather the same information the transform linker uses for the absolute intent
    if (!_cmsReadMediaWhitePoint(&WhitePointIn, hInput)) return FALSE;
    if (!_cmsReadCHAD(&ChromaticAdaptationMatrixIn, hInput)) return FALSE;

    if (!_cmsReadMediaWhitePoint(&WhitePointOut, hOutput)) return FALSE;
    if (!_cmsReadCHAD(&ChromaticAdaptationMatrixOut, hOutput)) return FALSE;

    // The matrix acts on PCS XYZ (D50 adapted), so the seed points have to be
    // expressed in that same space.
    WhiteInPCS = WhitePointIn;

    if (nGrayLevels > 0) {

        GrayInPCS = (cmsCIEXYZ*) _cmsCalloc(ContextID, nGrayLevels, sizeof(cmsCIEXYZ));
        if (GrayInPCS == NULL) return FALSE;

        // A neutral gray is an L* value with zero chrominance, evaluated against D50
        for (g = 0; g < nGrayLevels; g++) {

            cmsCIELab Lab;

            if (GrayL[g] < 0.0 || GrayL[g] > 100.0) {
                cmsSignalError(ContextID, cmsERROR_RANGE,
                               "cmsEvalAbsoluteIntentPreview: gray L* must be in the range 0..100");
                _cmsFree(ContextID, GrayInPCS);
                return FALSE;
            }

            Lab.L = GrayL[g];
            Lab.a = 0.0;
            Lab.b = 0.0;
            cmsLab2XYZ(cmsD50_XYZ(), &GrayInPCS[g], &Lab);
        }
    }

    // Walk the adaptation state from a non-adapted observer (d = 0) to a fully
    // adapted one (d = 1), reporting every intermediate state.
    for (i = 0; i < nPoints; i++) {

        cmsFloat64Number d = AdaptationAt(i, nPoints);
        cmsMAT3 m;

        if (!ComputeAbsoluteIntent(d,
                                   &WhitePointIn,  &ChromaticAdaptationMatrixIn,
                                   &WhitePointOut, &ChromaticAdaptationMatrixOut, &m)) {
            if (GrayInPCS != NULL) _cmsFree(ContextID, GrayInPCS);
            return FALSE;
        }

        if (WhitePointTrajectory != NULL)
            ApplyAbsoluteMatrix(&m, &WhiteInPCS, &WhitePointTrajectory[i]);

        if (GrayTrajectory != NULL) {
            for (g = 0; g < nGrayLevels; g++)
                ApplyAbsoluteMatrix(&m, &GrayInPCS[g],
                                    &GrayTrajectory[g * nPoints + i]);
        }
    }

    if (GrayInPCS != NULL) _cmsFree(ContextID, GrayInPCS);
    return TRUE;
}
