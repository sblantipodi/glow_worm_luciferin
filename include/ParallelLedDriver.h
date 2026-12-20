/*
  ParallelLedDriver.h - Glow Worm Luciferin for Firefly Luciferin
  All in one Bias Lighting system for PC

  Copyright © 2020 - 2026  Davide Perini

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <https://www.gnu.org/licenses/>.
*/

#pragma once

#include "LedSegments.h"

#if defined(LUCIFERIN_I2S_PARALLEL_SUPPORTED)
#include "I2sParallelLedDriver.h"
namespace ParallelLedDriver = I2sParallelLedDriver;
constexpr char parallelDriverName[] = "I2S";
#elif defined(LUCIFERIN_LCD_PARALLEL_SUPPORTED)
#include "LcdParallelLedDriver.h"
namespace ParallelLedDriver = LcdParallelLedDriver;
constexpr char parallelDriverName[] = "LCD_CAM";
#elif defined(LUCIFERIN_PARLIO_SUPPORTED)
#include "ParlioLedDriver.h"
namespace ParallelLedDriver = ParlioLedDriver;
constexpr char parallelDriverName[] = "PARLIO";
#endif
