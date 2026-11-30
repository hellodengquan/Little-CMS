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
//  adaptpreview: continuous adaptation preview for an absolute colorimetric
//  proof between two ICC profiles. It prints the XYZ trajectory followed by the
//  media white point and by a set of neutral grays while the observer adaptation
//  state d moves from 0 (no adaptation) to 1 (fully adapted, ICC v4 behaviour).
//  Both endpoints and the intermediate states are reported.
//
//  usage: adaptpreview [-n steps] [-g] <input/profile.icc> <output/profile.icc>
//

#include "lcms2.h"
#include <stdio.h>
#include <stdlib.h>


static
void Help(int code)
{
    fprintf(stderr,
        "adaptpreview - LittleCMS continuous adaptation preview [LittleCMS %2.2f]\n\n"
        "usage: adaptpreview [-n steps] [-g] <input profile> <output profile>\n\n"
        "  -n steps   number of adaptation samples across [0..1] (default %d, min 2)\n"
        "  -g         also report a default set of neutral gray trajectories\n\n"
        "The program walks the observer adaptation state d of the absolute\n"
        "colorimetric intent from d=0 (not adapted) to d=1 (fully adapted) and\n"
        "prints the media white point XYZ trajectory, plus neutral gray XYZ\n"
        "trajectories when -g is used. Every line shows the adaptation state, the\n"
        "trajectory kind and the XYZ values.\n",
        LCMS_VERSION / 1000.0, cmsMAXADAPTATIONSTEPS);
    exit(code);
}


static
void PrintXYZ(const char* kind, cmsUInt32Number index, cmsUInt32Number nPoints,
              const cmsCIEXYZ* xyz)
{
    cmsCIExyY xyY;
    cmsXYZ2xyY(&xyY, xyz);

    printf("%-5s d=%5.3f  X=%8.6f Y=%8.6f Z=%8.6f  x=%.4f y=%.4f\n",
           kind,
           (double) index / (double) (nPoints - 1),
           xyz -> X, xyz -> Y, xyz -> Z,
           xyY.x, xyY.y);
}


int main(int argc, char* argv[])
{
    int arg = 1;
    cmsUInt32Number nPoints = cmsMAXADAPTATIONSTEPS;
    cmsBool withGrays = FALSE;
    const char *inPath, *outPath;
    cmsHPROFILE hIn, hOut;
    cmsCIEXYZ* white = NULL;
    cmsCIEXYZ* grays = NULL;
    cmsFloat64Number grayL[4] = { 25.0, 50.0, 75.0, 90.0 };
    const cmsUInt32Number nGrays = 4;
    cmsUInt32Number i, g;
    int rc = 1;

    for (; arg < argc; arg++) {

        if (argv[arg][0] != '-') break;

        switch (argv[arg][1]) {

        case 'n':
            if (++arg >= argc) Help(1);
            nPoints = (cmsUInt32Number) atoi(argv[arg]);
            if (nPoints < 2) Help(1);
            break;

        case 'g':
            withGrays = TRUE;
            break;

        default:
            Help(1);
        }
    }

    if (argc - arg != 2) Help(0);

    inPath  = argv[arg];
    outPath = argv[arg + 1];

    hIn  = cmsOpenProfileFromFile(inPath, "r");
    hOut = cmsOpenProfileFromFile(outPath, "r");
    if (hIn == NULL || hOut == NULL) {
        fprintf(stderr, "Cannot open profiles '%s' and/or '%s'\n", inPath, outPath);
        goto cleanup;
    }

    white = (cmsCIEXYZ*) calloc(nPoints, sizeof(cmsCIEXYZ));
    if (withGrays)
        grays = (cmsCIEXYZ*) calloc((size_t) nPoints * nGrays, sizeof(cmsCIEXYZ));

    if (white == NULL || (withGrays && grays == NULL)) {
        fprintf(stderr, "Out of memory\n");
        goto cleanup;
    }

    if (!cmsEvalAbsoluteIntentPreview(NULL, hIn, hOut, nPoints, white,
                                      withGrays ? nGrays : 0,
                                      withGrays ? grayL : NULL, grays)) {
        fprintf(stderr, "Adaptation preview failed\n");
        goto cleanup;
    }

    printf("Absolute colorimetric adaptation preview\n");
    printf("  input profile : %s\n", inPath);
    printf("  output profile: %s\n", outPath);
    printf("\nMedia white point trajectory:\n");
    for (i = 0; i < nPoints; i++)
        PrintXYZ("white", i, nPoints, &white[i]);

    if (withGrays) {
        for (g = 0; g < nGrays; g++) {
            printf("\nNeutral gray L*=%.0f trajectory:\n", grayL[g]);
            for (i = 0; i < nPoints; i++)
                PrintXYZ("gray", i, nPoints, &grays[g * nPoints + i]);
        }
    }

    rc = 0;

cleanup:
    if (hIn  != NULL) cmsCloseProfile(hIn);
    if (hOut != NULL) cmsCloseProfile(hOut);
    free(white);
    free(grays);
    return rc;
}
