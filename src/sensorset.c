/*
 * GPUInfo: putting a newer sensor reading into a report.
 *
 * A reading (GPUInfo SENSORS, or gi_collect_sensors()) numbers its sensor
 * objects and drivers itself, in the order it met them. The report refers
 * to sensors from three places: drivers[].exposes, sensors.objects[]
 * .exposed_by and virgl.provider. All three are replaced from the reading
 * together, with the reading's drivers mapped onto the report's, so no
 * reference can point at a sensor of another reading.
 */
#include "gpuinfo.h"

#include <stdio.h>
#include <string.h>

/* A driver's identity across readings: its name and the PCI devices it
   declares; drivers with the same identity are told apart by order */
static void driver_key(const gj *d, char *buf, size_t len)
{
    const gj *p;
    size_t n = (size_t)snprintf(buf, len, "%s|", gj_get_s(d, "name") ? gj_get_s(d, "name") : "?");
    for (p = gj_get(d, "pci") ? gj_get(d, "pci")->first : NULL; p && n < len; p = p->next)
        n += (size_t)snprintf(buf + n, len - n, "%s,", p->s ? p->s : "?");
}

static int occurrence(const gj *list, const gj *d, const char *key)
{
    const gj *x;
    char k[200];
    int n = 0;
    for (x = list ? list->first : NULL; x && x != d; x = x->next)
    {
        driver_key(x, k, sizeof(k));
        n += !strcmp(k, key);
    }
    return n;
}

/* The driver of list with this key and occurrence */
static const gj *driver_at(const gj *list, const char *key, int nth)
{
    const gj *x;
    char k[200];
    for (x = list ? list->first : NULL; x; x = x->next)
    {
        driver_key(x, k, sizeof(k));
        if (!strcmp(k, key) && nth-- == 0)
            return x;
    }
    return NULL;
}

/* The report's id for a driver id of the reading, or NULL */
static const char *map_driver(const gj *rdrivers, const gj *sdrivers, const char *sid)
{
    const gj *x, *y;
    char key[200];
    for (x = sdrivers ? sdrivers->first : NULL; x; x = x->next)
        if (gj_get_s(x, "id") && sid && !strcmp(gj_get_s(x, "id"), sid))
        {
            driver_key(x, key, sizeof(key));
            y = driver_at(rdrivers, key, occurrence(sdrivers, x, key));
            return y ? gj_get_s(y, "id") : NULL;
        }
    return NULL;
}

int gi_apply_sensor_set(gj *r, const gj *set)
{
    const gj *ns = gj_get(set, "sensors"), *sdrivers = gj_get(set, "drivers"), *prov = gj_get(set, "virgl_provider");
    gj *rdrivers = gj_get(r, "drivers"), *sens, *o, *d, *vg;
    long long gen = 0;

    if (!r || !ns || ns->type != GJ_OBJ)
        return 0;
    gj_get_i(gj_get(r, "sensors"), "generation", &gen);
    sens = gj_put(r, "sensors", gj_clone(ns));
    gj_put(sens, "generation", gj_int(gen + 1));

    /* sensors.objects[].exposed_by: the reading's driver ids become the
       report's; a driver the report does not have is dropped */
    for (o = gj_get(sens, "objects") ? gj_get(sens, "objects")->first : NULL; o; o = o->next)
    {
        gj *eb = gj_get(o, "exposed_by"), *nb, *e;
        if (!eb)
            continue;
        nb = gj_arr();
        for (e = eb->first; e; e = e->next)
        {
            const char *id = map_driver(rdrivers, sdrivers, e->s);
            if (id)
                gj_push(nb, gj_str(id));
        }
        gj_put(o, "exposed_by", nb);
    }

    /* drivers[].exposes: from the same reading (its sensor ids are the
       ones now in the report); a driver the reading lacks exposes none */
    for (d = rdrivers ? rdrivers->first : NULL; d; d = d->next)
    {
        char key[200];
        const gj *sd;
        driver_key(d, key, sizeof(key));
        sd = driver_at(sdrivers, key, occurrence(rdrivers, d, key));
        gj_put(d, "exposes", sd && gj_get(sd, "exposes") ? gj_clone(gj_get(sd, "exposes")) : gj_arr());
    }

    /* virgl.provider: the reading's, or none */
    if ((vg = gj_get(r, "virgl")))
    {
        if (prov && prov->type == GJ_OBJ)
            gj_put(vg, "provider", gj_clone(prov));
        else
            gj_remove(vg, "provider");
    }
    return 1;
}
