#ifndef _SOUNDTEST_H_
#define _SOUNDTEST_H_

//used by /TEST. returns 1 if the tune was played, 0 if there is too little memory, -1 if the Sound Blaster emulation does not answer
int SOUNDTEST_Play(int sb_port, int sb_type, int dma, int fm_enabled);

#endif
