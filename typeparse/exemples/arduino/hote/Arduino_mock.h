#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2
#define LOW 0
#define HIGH 1
struct SerialMock {
  void begin(long) {}
  int available() { return 1; }
  int read() { int c = getchar(); if (c == EOF) exit(0); return c; }
  size_t write(const uint8_t *p, size_t n) { size_t r = fwrite(p, 1, n, stdout); fflush(stdout); return r; }
};
static SerialMock Serial;
static void pinMode(int p, int m) { fprintf(stderr, "     (c++) pinMode(%d, %d)\n", p, m); }
static void digitalWrite(int p, int v) { fprintf(stderr, "     (c++) digitalWrite(%d, %d)\n", p, v); }
static void analogWrite(int p, int v) { fprintf(stderr, "     (c++) analogWrite(%d, %d)\n", p, v); }
static int pot = 0;
static int analogRead(int p) { int v = pot; pot = (pot + 333) % 1024; fprintf(stderr, "     (c++) analogRead(%d) = %d\n", p, v); return v; }
