/* online_game.h - this game's names for the kit's shared online pieces: the one file a game writes.
 *
 * joincode.cpp/.h and room.cpp/.h are the kit's (its dkit/templates/native/online/, kept in step
 * by `dkit vendored`), the same in every port that has online play; X-Men 2's were the first, with these
 * names written in. Each game says here what its codes start with, what its room's packets start with,
 * the prefix of its test switches and its name in the version message.
 */
#pragma once

#define ONLINE_CODE_PREFIX "BAT"          /* in front of every join code: 1-4 characters, the first a letter
                                             (a code's payload starts with a digit 4-7) */
#define ONLINE_ROOM_MAGIC  "BRROOM1 "     /* the room protocol's first word, then a space: another game's
                                             room never seats this game's players */
#define ONLINE_ENV(name)   "BR_" name     /* the tests' switches: BR_ROOM_BIND, BR_ROOM_VERSION */
#define ONLINE_GAME_NAME   "The Adventures of Batman and Robin for PC"   /* "...the same version of NAME" */
