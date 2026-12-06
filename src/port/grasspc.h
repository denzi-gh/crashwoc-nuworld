#ifndef NW_PORT_GRASSPC_H
#define NW_PORT_GRASSPC_H

#include <stdbool.h>

struct nugscn_s;
struct nuinstance_s;
struct nuvec_s;
struct nuvec4_s;

bool nw_grass_load(const char *gra, struct nugscn_s *scene);
bool nw_grass_rebuild(void);
void nw_grass_reset(void);

void nw_grass_retail_points(struct nuvec4_s *points, int count, const struct nuvec_s *centre, float radius);
bool nw_wind_capacity(int groups, int instances);
void nw_wind_grass_group(struct nuinstance_s *instance, struct nuvec4_s *points, int count,
                         float wind, float height, bool reactive, const float *yaw);

#endif
