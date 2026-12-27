//SBEMU /TEST: play a short tune, first half with FM, second half with 8-bit DMA
//SPDX-License-Identifier: GPL-2.0-only AND MIT
//
//dsp_write(), dsp_read(), dsp_reset() and dma8_setup() are unmodified copies from
//sbtest.c in SBUSB, commit 5123593 (MIT license):
//https://github.com/shad0v79/SBUSB---DOS-Sound-Blaster-driver-emulator-for-USB-Soundcards
//
// Copyright (c) 2026 Lukasz Bolesta, with the help of Claude (Anthropic)
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <dos.h>
#include <conio.h>
#include <dpmi.h>
#include <sys/movedata.h>
#include <sbemu.h>
#include "soundtest.h"

#define SOUNDTEST_NOTES 4
#define SOUNDTEST_NOTE_MS 220
#define SOUNDTEST_DIGITAL_BEAT 6              //start of digital part, 3/4 time: C D E | F - - | F E D | C
#define SOUNDTEST_RATE 22050
#define SOUNDTEST_SAMPLES (SOUNDTEST_RATE*5/4)
#define SOUNDTEST_FADE 4096                   //fade out, in samples
#define SOUNDTEST_BLOCK (SOUNDTEST_RATE*2)    //tune and silence, less than 64K. stopped before the end, so there is no IRQ to handle

#define SOUNDTEST_OCTAVE 5
#define SOUNDTEST_KEYON 0x20

static const int SOUNDTEST_Hertz[SOUNDTEST_NOTES] = {698, 659, 587, 523}; //F E D C
static const int SOUNDTEST_OPLFreq[SOUNDTEST_NOTES] = {345, 387, 435, 460}; //C D E F

static uclock_t SOUNDTEST_Start;
static int SOUNDTEST_Selector;

static void SOUNDTEST_WaitBeat(int beat)
{
    while(uclock() < SOUNDTEST_Start + (uclock_t)beat*SOUNDTEST_NOTE_MS*UCLOCKS_PER_SEC/1000);
}

static void SOUNDTEST_ShowNote(int note)
{
    fprintf(stderr, note < SOUNDTEST_NOTES-1 ? "." : " done"); //one step per note
}

static void SOUNDTEST_FM(int reg, int val)
{
    outportb(0x388, reg);
    for(int i = 0; i < 6; ++i) inportb(0x388); //delay required by OPL2
    outportb(0x389, val);
    for(int i = 0; i < 35; ++i) inportb(0x388);
}

static void SOUNDTEST_PlayFM(void)
{
    static const int slot[SOUNDTEST_NOTES] = {0, 1, 2, 8}; //operator offset of channel 0-3
    outportb(0x38A, 0x05); outportb(0x38B, 0); //OPL3 mode off, a game may have left it on
    SOUNDTEST_FM(0x01, 0);
    SOUNDTEST_FM(0xBD, 0);
    //SBEMU pauses the FM emulation when no key is on, so silence what is left of earlier notes
    for(int i = 0; i < 9; ++i)
        SOUNDTEST_FM(0xB0+i, 0);
    for(int i = 0; i < 0x16; ++i)
    {
        SOUNDTEST_FM(0x40+i, 0x3F);
        SOUNDTEST_FM(0x80+i, 0xFF);
        SOUNDTEST_FM(0xE0+i, 0); //sine
    }
    SOUNDTEST_Start = uclock();
    for(int i = 0; i < SOUNDTEST_NOTES; ++i)
    {
        SOUNDTEST_FM(0x20+slot[i], 0x01); SOUNDTEST_FM(0x23+slot[i], 0x01); //multiplier
        SOUNDTEST_FM(0x40+slot[i], 0x20); SOUNDTEST_FM(0x43+slot[i], 0x02); //level
        SOUNDTEST_FM(0x60+slot[i], 0xF4); SOUNDTEST_FM(0x63+slot[i], 0x83); //attack, decay. ~10 ms carrier attack for a soft start
        SOUNDTEST_FM(0x80+slot[i], 0xF6); SOUNDTEST_FM(0x83+slot[i], 0xF6); //sustain, release
        SOUNDTEST_FM(0xC0+i, 0);
        SOUNDTEST_FM(0xA0+i, SOUNDTEST_OPLFreq[i]&0xFF);
        SOUNDTEST_FM(0xB0+i, SOUNDTEST_KEYON | (SOUNDTEST_OCTAVE<<2) | (SOUNDTEST_OPLFreq[i]>>8));
        if(i > 0)
            SOUNDTEST_FM(0xB0+i-1, (SOUNDTEST_OCTAVE<<2) | (SOUNDTEST_OPLFreq[i-1]>>8)); //key off
        SOUNDTEST_ShowNote(i);
        SOUNDTEST_WaitBeat(i+1);
    }
    SOUNDTEST_FM(0x63+slot[SOUNDTEST_NOTES-1], 0x88); //fade out before the last key off, or it can click
    SOUNDTEST_WaitBeat(SOUNDTEST_NOTES+1);
    SOUNDTEST_FM(0xB0+SOUNDTEST_NOTES-1, (SOUNDTEST_OCTAVE<<2) | (SOUNDTEST_OPLFreq[SOUNDTEST_NOTES-1]>>8));
}

//definitions needed by the code from sbtest.c
#define inb(port) inportb(port)
#define outb(port, val) outportb(port, val)
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
static u16 base, dma8;
static u32 buf_lin;

//begin of code from sbtest.c, unmodified ------------------------------------
static int dsp_write(u8 v)
{
    u32 i;
    for (i = 0; i < 100000; i++) if (!(inb(base + 0xC) & 0x80)) { outb(base + 0xC, v); return 1; }
    return 0;
}
static int dsp_read(void)
{
    u32 i;
    for (i = 0; i < 100000; i++) if (inb(base + 0xE) & 0x80) return inb(base + 0xA);
    return -1;
}
static int dsp_reset(void)
{
    int i;
    outb(base + 6, 1);
    for (i = 0; i < 16; i++) inb(base + 6);   /* > 3 us */
    outb(base + 6, 0);
    for (i = 0; i < 1000; i++) if (dsp_read() == 0xAA) return 1;
    return 0;
}
static void dma8_setup(u32 bytes, int autoinit)
{
    static const u8 page[4] = { 0x87, 0x83, 0x81, 0x82 };
    u16 c = dma8 & 3;
    outb(0x0A, 4 | c);
    outb(0x0C, 0);
    outb(0x0B, (autoinit ? 0x58 : 0x48) | c);
    outb(c * 2, (u8)buf_lin); outb(c * 2, (u8)(buf_lin >> 8));
    outb(page[c], (u8)(buf_lin >> 16));
    outb(c * 2 + 1, (u8)(bytes - 1)); outb(c * 2 + 1, (u8)((bytes - 1) >> 8));
    outb(0x0A, c);
}
//end of code from sbtest.c --------------------------------------------------

//approximated sine, phase: 0-65535, result: +-8192. integer only, FPU may not exist
static int SOUNDTEST_Wave(uint32_t phase)
{
    int x = (int)(phase&0xFFFF) - 32768;
    return -(x*(32768-abs(x)) >> 15);
}

static void SOUNDTEST_MakeTune(uint8_t* out)
{
    uint32_t phase[SOUNDTEST_NOTES] = {0};
    int loud[SOUNDTEST_NOTES];
    for(int i = 0; i < SOUNDTEST_NOTES; ++i) loud[i] = 1800<<10; //near full scale, to reduce 8-bit quantization noise
    for(int k = 0; k < SOUNDTEST_SAMPLES; ++k)
    {
        int v = 0;
        for(int i = 0; i < SOUNDTEST_NOTES && k >= i*SOUNDTEST_RATE/1000*SOUNDTEST_NOTE_MS; ++i)
        {
            v += (SOUNDTEST_Wave(phase[i]) + SOUNDTEST_Wave(phase[i]*2)/4) * (loud[i]>>10) >> 18;
            phase[i] += SOUNDTEST_Hertz[i]*65536/SOUNDTEST_RATE;
            loud[i] -= loud[i] >> (k >= (i+1)*SOUNDTEST_RATE/1000*SOUNDTEST_NOTE_MS ? 10 : 13); //decay, faster on release
        }
        if(k > SOUNDTEST_SAMPLES-SOUNDTEST_FADE) v = v*(SOUNDTEST_SAMPLES-k)/SOUNDTEST_FADE;
        out[k] = 128 + v;
    }
}

static void SOUNDTEST_PlayDigital(void)
{
    dma8_setup(SOUNDTEST_BLOCK, 0);
    dsp_write(SBEMU_CMD_DAC_SPEAKER_ON);
    dsp_write(SBEMU_CMD_SET_TIMECONST); dsp_write(256-1000000/SOUNDTEST_RATE);
    SOUNDTEST_WaitBeat(SOUNDTEST_DIGITAL_BEAT);
    dsp_write(SBEMU_CMD_8BIT_OUT_1);
    dsp_write((SOUNDTEST_BLOCK-1)&0xFF); dsp_write((SOUNDTEST_BLOCK-1)>>8);
    for(int i = 0; i < SOUNDTEST_NOTES; ++i)
    {
        SOUNDTEST_WaitBeat(SOUNDTEST_DIGITAL_BEAT+i);
        SOUNDTEST_ShowNote(i);
    }
    SOUNDTEST_WaitBeat(SOUNDTEST_DIGITAL_BEAT+SOUNDTEST_NOTES);
}

static void SOUNDTEST_Mixer(int reg, int val)
{
    outportb(base+SBEMU_PORT_MIXER, reg);
    outportb(base+SBEMU_PORT_MIXER_DATA, val);
}

static void SOUNDTEST_Stop(void)
{
    SOUNDTEST_WaitBeat(SOUNDTEST_DIGITAL_BEAT+SOUNDTEST_NOTES+2); //the tune has ended, but not the block
    dsp_reset();
    SOUNDTEST_Mixer(SBEMU_MIXERREG_RESET, 0);
    __dpmi_free_dos_memory(SOUNDTEST_Selector);
}

int SOUNDTEST_Play(int sb_port, int sb_type, int dma, int fm_enabled)
{
    //generate PCM before playing, so CPU speed doesn't affect the timing
    const int paragraphs = (SOUNDTEST_BLOCK*2+15)>>4;
    uint8_t* tune = (uint8_t*)malloc(SOUNDTEST_BLOCK);
    int segment = tune ? __dpmi_allocate_dos_memory(paragraphs, &SOUNDTEST_Selector) : -1; //selector: free paragraphs if it fails
    if(segment == -1)
    {
        textcolor(RED);
        cprintf("The sound test needs %d KB more conventional memory.\r\n", (paragraphs-SOUNDTEST_Selector)/64+1);
        textcolor(LIGHTGRAY);
        free(tune);
        return 0;
    }
    base = sb_port;
    dma8 = dma;
    buf_lin = segment<<4;
    if((buf_lin&0xFFFF) + SOUNDTEST_BLOCK > 0x10000) //DMA cannot cross a 64K boundary
        buf_lin = (buf_lin+0xFFFF)&~0xFFFF;
    memset(tune, 128, SOUNDTEST_BLOCK);
    SOUNDTEST_MakeTune(tune);
    dosmemput(tune, SOUNDTEST_BLOCK, buf_lin);
    free(tune);

    int found = dsp_reset();
    if(found)
    {
        SOUNDTEST_Mixer(SBEMU_MIXERREG_RESET, 0); //a game may have left it muted
        SOUNDTEST_Mixer(SBEMU_MIXERREG_VOICESTEREO, sb_type == 6 ? 0xCC : 0x44); //balance with FM. SB16 has 2 dB steps
        SOUNDTEST_Mixer(SBEMU_MIXERREG_VOICEVOL, 0x02); //the same for SB 2.0

        _setcursortype(_NOCURSOR);
        fprintf(stderr, "Playing a short tune in two parts:\n1. FM sound              ");
        SOUNDTEST_Start = uclock();
        if(fm_enabled)
            SOUNDTEST_PlayFM();
        else
            fprintf(stderr, "... skipped");
        fprintf(stderr, "\n2. Digital sound (8-bit) ");
        SOUNDTEST_PlayDigital();
        fprintf(stderr, "\n");
        _setcursortype(_NORMALCURSOR);
        atexit(SOUNDTEST_Stop); //the last note fades out while the result is shown
    }
    else
    {
        textcolor(RED);
        cprintf("The Sound Blaster emulation does not answer (port %x).\r\n", sb_port);
        textcolor(LIGHTGRAY);
        fprintf(stderr, "-> To fix it, use the HDPMI32I.EXE that comes with SBEMU, not another HDPMI.\n");
        __dpmi_free_dos_memory(SOUNDTEST_Selector);
    }
    return found;
}
