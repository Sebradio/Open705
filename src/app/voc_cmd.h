/* The vocoders' task and the console's "voc" command (voc_cmd.c). */
#ifndef VOC_CMD_H
#define VOC_CMD_H

void voc_start(void);                   /* before the scheduler */
int cmd_voc(int argc, char **argv);

#endif
