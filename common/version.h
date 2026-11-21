/*
Copyright (C) 2010-2024 Srivats P.

This file is part of "Ostinato"

This is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>
*/

#ifndef _OST_VERSION_H
#define _OST_VERSION_H

// Defined in the CMake-generated version.cpp (target ostversion).
// Every user must include this header instead of declaring its own extern:
// MSVC encodes the type in the decorated name, so 'extern char *version'
// would not link against 'const char *version'.
extern const char *version;
extern const char *revision;

#endif
