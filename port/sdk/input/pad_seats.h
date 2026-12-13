// port/sdk/input (Linux host): which controller slot a gamepad that is present but not yet open belongs on.
//
// Every slot looks for a pad on its own timer, so the decision cannot be "the slot that looks first takes the first
// pad it finds": a pad that connects after launch would land on whichever empty slot happened to look next, and a
// second pad could end up on slot 2 or 3 with player 2 left without a controller. Each slot instead works out the same
// assignment for all slots from what is present, and opens only the pad that assignment gives it:
//
//   1. A hardware pad goes back to the slot that last held it (its identity is remembered when the slot loses it), so
//      pads that drop out and return in another order (Bluetooth reconnect, a pad that slept in a cutscene) keep their
//      players.
//   2. The other hardware pads fill the free slots from the lowest, in device order.
//   3. Virtual Steam Input pads duplicate hardware pads: they are used, lowest empty slot first, only while no hardware
//      pad is open or present. A slot holding one counts as free for a hardware pad (the host drops the virtual pad).
#ifndef PORT_INPUT_PAD_SEATS_H
#define PORT_INPUT_PAD_SEATS_H

#define PORT_PAD_RANK_VIRTUAL 1
#define PORT_PAD_RANK_HARDWARE 2

typedef struct {
    int open;       // a pad is open on this slot
    int rank;       // of the open pad (PORT_PAD_RANK_*)
    const char *id; // identity of the hardware pad the slot holds or last held; "": none
} port_pad_seat;

typedef struct {
    int rank;       // PORT_PAD_RANK_*
    const char *id; // identity (Bluetooth address, else the port it is plugged in); "": unknown
} port_pad_candidate;

static inline int port_pad_id_equal(const char *a, const char *b)
{
    if (a == 0 || b == 0 || a[0] == 0)
        return 0;
    for (; *a != 0 && *a == *b; a++, b++) {
    }
    return *a == *b;
}

// The candidate (index into `candidates`, in device order, none of them open on a slot) that slot `user` should open
// now, or -1. `seats` has `seat_count` entries (at most 8).
static inline int port_pad_seat_choose(const port_pad_seat *seats, unsigned seat_count, unsigned user,
                                       const port_pad_candidate *candidates, unsigned candidate_count)
{
    int seat_pad[8];
    if (seat_count > 8 || user >= seat_count)
        return -1;
    int hardware_about = 0;
    for (unsigned s = 0; s < seat_count; s++) {
        seat_pad[s] = -1;
        hardware_about |= seats[s].open && seats[s].rank >= PORT_PAD_RANK_HARDWARE;
    }
    for (unsigned c = 0; c < candidate_count; c++)
        hardware_about |= candidates[c].rank >= PORT_PAD_RANK_HARDWARE;

    // 1. returning hardware pads, each to the slot that last held it
    for (unsigned c = 0; c < candidate_count; c++) {
        if (candidates[c].rank < PORT_PAD_RANK_HARDWARE)
            continue;
        for (unsigned s = 0; s < seat_count; s++) {
            const int taken = seats[s].open && seats[s].rank >= PORT_PAD_RANK_HARDWARE;
            if (!taken && seat_pad[s] < 0 && port_pad_id_equal(candidates[c].id, seats[s].id)) {
                seat_pad[s] = (int)c;
                break;
            }
        }
    }
    // 2. the other hardware pads, lowest free slot first
    for (unsigned c = 0; c < candidate_count; c++) {
        if (candidates[c].rank < PORT_PAD_RANK_HARDWARE)
            continue;
        int placed = 0;
        for (unsigned s = 0; s < seat_count && !placed; s++)
            placed = seat_pad[s] == (int)c;
        for (unsigned s = 0; s < seat_count && !placed; s++) {
            const int taken = seats[s].open && seats[s].rank >= PORT_PAD_RANK_HARDWARE;
            if (!taken && seat_pad[s] < 0) {
                seat_pad[s] = (int)c;
                placed = 1;
            }
        }
    }
    // 3. virtual pads, only with no hardware pad about
    if (!hardware_about) {
        for (unsigned c = 0; c < candidate_count; c++) {
            if (candidates[c].rank != PORT_PAD_RANK_VIRTUAL)
                continue;
            for (unsigned s = 0; s < seat_count; s++) {
                if (!seats[s].open && seat_pad[s] < 0) {
                    seat_pad[s] = (int)c;
                    break;
                }
            }
        }
    }
    return seat_pad[user];
}

#endif // PORT_INPUT_PAD_SEATS_H
