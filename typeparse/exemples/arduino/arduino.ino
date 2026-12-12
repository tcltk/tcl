// arduino.ino --
//
// FR : Le côté carte du protocole de protocole.tcl (Arduino Uno). Chaque
//      struct correspond champ pour champ à un type Tcl du même nom :
//        type def c_pwm {{u8}broche; {u8}rapport}   <->  struct c_pwm
//        type def reponse {... {u16le}valeur ...}   <->  uint16_t valeur
//      (l'AVR est little-endian, comme u16le).
// EN : The board side of the protocol in protocole.tcl (Arduino Uno). Each
//      struct matches a Tcl type of the same name, field for field
//      (the AVR is little-endian, like u16le).
//
//   Requête / request : AA genre corps... somme   (somme = XOR genre ^ corps)
//   Réponse / reply   : 55 genre statut valeur(u16le) somme

#include <stdint.h>

struct __attribute__((packed)) c_mode   { uint8_t broche; uint8_t mode;    };
struct __attribute__((packed)) c_ecrire { uint8_t broche; uint8_t niveau;  };
struct __attribute__((packed)) c_lire   { uint8_t broche;                  };
struct __attribute__((packed)) c_pwm    { uint8_t broche; uint8_t rapport; };

struct __attribute__((packed)) reponse {
  uint8_t  debut;      // 0x55
  uint8_t  genre;
  uint8_t  statut;     // 0 ok, 1 broche invalide, 2 commande inconnue, 3 somme fausse
  uint16_t valeur;     // analogRead : 0..1023
  uint8_t  somme;      // XOR de genre, statut, valeur
};

enum { MODE = 1, ECRIRE = 2, LIRE = 3, PWM = 4 };
enum { OK = 0, BROCHE = 1, INCONNUE = 2, SOMME = 3 };

static uint8_t tailleCorps(uint8_t genre) {
  switch (genre) {
    case MODE:   return sizeof(c_mode);
    case ECRIRE: return sizeof(c_ecrire);
    case LIRE:   return sizeof(c_lire);
    case PWM:    return sizeof(c_pwm);
    default:     return 0;
  }
}

static bool estPwm(uint8_t b) {
  return b == 3 || b == 5 || b == 6 || b == 9 || b == 10 || b == 11;
}

static uint8_t lireOctet() {
  while (Serial.available() == 0) { }
  return (uint8_t) Serial.read();
}

static void repondre(uint8_t genre, uint8_t statut, uint16_t valeur) {
  reponse r;
  r.debut = 0x55;
  r.genre = genre;
  r.statut = statut;
  r.valeur = valeur;
  const uint8_t *p = (const uint8_t *) &r;
  uint8_t s = 0;
  for (uint8_t i = 1; i < sizeof(r) - 1; i++) s ^= p[i];
  r.somme = s;
  Serial.write((const uint8_t *) &r, sizeof(r));
}

void setup() {
  Serial.begin(115200);
}

void loop() {
  if (lireOctet() != 0xAA) return;            // attendre le début / wait for start
  uint8_t genre = lireOctet();
  uint8_t n = tailleCorps(genre);
  if (n == 0) { repondre(genre, INCONNUE, 0); return; }

  uint8_t corps[4];
  uint8_t s = genre;
  for (uint8_t i = 0; i < n; i++) { corps[i] = lireOctet(); s ^= corps[i]; }
  if (lireOctet() != s) { repondre(genre, SOMME, 0); return; }

  switch (genre) {
    case MODE: {
      const c_mode *c = (const c_mode *) corps;
      if (c->broche > 19 || c->mode > 2) { repondre(genre, BROCHE, 0); return; }
      pinMode(c->broche, c->mode == 0 ? INPUT : c->mode == 1 ? OUTPUT : INPUT_PULLUP);
      repondre(genre, OK, 0);
      break;
    }
    case ECRIRE: {
      const c_ecrire *c = (const c_ecrire *) corps;
      if (c->broche > 19) { repondre(genre, BROCHE, 0); return; }
      digitalWrite(c->broche, c->niveau ? HIGH : LOW);
      repondre(genre, OK, 0);
      break;
    }
    case LIRE: {
      const c_lire *c = (const c_lire *) corps;
      if (c->broche < 14 || c->broche > 19) { repondre(genre, BROCHE, 0); return; }
      repondre(genre, OK, (uint16_t) analogRead(c->broche));
      break;
    }
    case PWM: {
      const c_pwm *c = (const c_pwm *) corps;
      if (!estPwm(c->broche)) { repondre(genre, BROCHE, 0); return; }
      analogWrite(c->broche, c->rapport);
      repondre(genre, OK, 0);
      break;
    }
  }
}
