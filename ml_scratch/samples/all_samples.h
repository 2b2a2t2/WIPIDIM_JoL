/*
 * Copyright (c) 2024 Marcel Licence
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 * Dieses Programm ist Freie Software: Sie können es unter den Bedingungen
 * der GNU General Public License, wie von der Free Software Foundation,
 * Version 3 der Lizenz oder (nach Ihrer Wahl) jeder neueren
 * veröffentlichten Version, weiter verteilen und/oder modifizieren.
 *
 * Dieses Programm wird in der Hoffnung bereitgestellt, dass es nützlich sein wird, jedoch
 * OHNE JEDE GEWÄHR,; sogar ohne die implizite
 * Gewähr der MARKTFÄHIGKEIT oder EIGNUNG FÜR EINEN BESTIMMTEN ZWECK.
 * Siehe die GNU General Public License für weitere Einzelheiten.
 *
 * Sie sollten eine Kopie der GNU General Public License zusammen mit diesem
 * Programm erhalten haben. Wenn nicht, siehe <https://www.gnu.org/licenses/>.
 */

/**
 * @file all_samples.h
 * @author Marcel Licence
 * @date 20.10.2024
 *
 * @brief This file links some samples into the project
 */

#include "../config.h"

#include "src_part1.h" /* 1.25 s part from 8.0 s of good_source_of_scratch_part2.mp3 */
#include "src_part2.h" /* 1.25 s part from 16.0 s of good_source_of_scratch_part2.mp3 */
#include "src_part3.h" /* 1.25 s part from 23.0 s of good_source_of_scratch_part2.mp3 */
#include "src_part4.h" /* 1.25 s part from 31.0 s of good_source_of_scratch_part2.mp3 */
#include "good_source_of_scratch_part2.h" /* 6 s clip from good_source_of_scratch_part2.mp3 (16bit mono 44.1 kHz WAV) */


struct sample_list_s
{
    const unsigned char *data;
    int len;
} ;


/* slots 0..4 = flash samples; slots 5..12 are filled at boot from the SD card (PSRAM) */
struct sample_list_s sample_list[SAMPLE_TOTAL_COUNT] =
{
    {_acSrcPart1, sizeof(_acSrcPart1)},
    {_acSrcPart2, sizeof(_acSrcPart2)},
    {_acSrcPart3, sizeof(_acSrcPart3)},
    {_acSrcPart4, sizeof(_acSrcPart4)},
    {_acgood_source_of_scratch_part2, sizeof(_acgood_source_of_scratch_part2)},
};
