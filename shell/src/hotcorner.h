// The hot zones (hotcorner.c): the corners and the middle of the edges, each with an action. hotspot_conf_load is declared in shell.h with the other core
// entry points the verbs use. See the top of hotcorner.c for the owners.
#pragma once

struct shell;

void hotcorner_check(struct shell *shell);   // after every pointer move: is it resting in a zone
