/* The player's choice of the game's painted shadows (the .shd files under the characters), apart from the game's
   headers so that the frontend needs none of them. */
#ifndef NW_PORT_SHADCOM_OPTION_H
#define NW_PORT_SHADCOM_OPTION_H

/* [video] shd_shadows: 0 auto (not where the sun's PC shadows reach), 1 on (always, as the game), 2 off;
   NUWORLD_SHD=auto, =on or =off overrides it. Any thread. */
void nw_shd_set_option(int mode);

#endif
