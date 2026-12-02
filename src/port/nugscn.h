#ifndef NUWORLD_PORT_NUGSCN_H
#define NUWORLD_PORT_NUGSCN_H

struct nugscn_s;

/* A scene the game drops without this is freed when a later load overwrites its heap range. */
void nw_gscn_remove(struct nugscn_s *scene);

struct nugobj_s;
/* An object's centre and radii from its min and max, as the loader works them out (r stays 0, as in retail). */
void nw_gscn_gobj_bounds(struct nugobj_s *gobj);

#endif
