/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file view3d_gl.h Drawing the main map in 3D with OpenGL ES 3.0. */

#ifndef VIDEO_VIEW3D_GL_H
#define VIDEO_VIEW3D_GL_H

#include "../gfx_type.h"

using OGLProc = void (*)();
using GetOGLProcAddressProc = OGLProc (*)(const char *proc);

bool View3DInit(GetOGLProcAddressProc get_proc);
void View3DPrepare();
bool View3DPaint();
void View3DContextLost();

/** What draws the detailed look. */
namespace Detailed3D {
bool Init(GetOGLProcAddressProc get_proc);
void Prepare();
bool Paint();
void Leave();
void ContextLost();
}

#endif /* VIDEO_VIEW3D_GL_H */
