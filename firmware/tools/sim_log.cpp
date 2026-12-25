// Writes the serial output of a simulated board to stdout: power-on
// self-test, then one or more training runs, exactly as the firmware
// prints them. Used to make sample_log.txt for plot_training.py, and to
// see what a run looks like before the boards arrive.
//
// Build and run from firmware/ (needs only g++): see README, "Training
// log". Arguments: [runs] [ADC noise in LSB] [seed] [switches, X1 then X2].
// The switches pick the function: 00 XOR (default), 11 AND, 10 OR, 01 NAND.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board_map.h"
#include "controller.h"
#include "self_test.h"
#include "sim_board.h"
#include "trainer.h"

using namespace eqprop;

int main(int argc, char** argv) {
  int runs = argc > 1 ? atoi(argv[1]) : 1;
  sim::Config c;
  if (argc > 2) c.adcNoiseLsb = atof(argv[2]);
  if (argc > 3) c.seed = static_cast<uint32_t>(atoi(argv[3]));
  if (argc > 4 && strlen(argv[4]) == 2) {
    c.switchX1 = argv[4][0] == '1';
    c.switchX2 = argv[4][1] == '1';
  }
  sim::Board b(c);
  Network net = loadP(&kBoardNetwork);
  Trainer trainer(b);
  Controller app(b, trainer, net);
  b.println("EQPROP,firmware,0.6.0,simulated board");
  PostResult post = SelfTest(b).run();
  if (post.passed()) {
    app.begin(post);
    for (int i = 0; i < runs; i++) app.train(1000u + 17u * static_cast<uint32_t>(i) + c.seed);
  }
  for (const auto& l : b.lines()) printf("%s\n", l.c_str());
  return post.passed() ? 0 : 1;
}
