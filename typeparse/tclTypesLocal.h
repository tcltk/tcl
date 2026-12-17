/*
 * tclTypesLocal.h --
 *
 *	Déclarations internes partagées entre les fichiers issus de
 *	tclTypes.c. Engendré par le découpage : ce qui était statique et
 *	traverse un fichier y devient MODULE_SCOPE.
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#ifndef TCLTYPESLOCAL_H
#define TCLTYPESLOCAL_H

/* v18m : les interrupteurs TCL_TYPE_NO…, relus quand l'environnement change */
#define VEC_ENV_NOVECLOOP	1

#define VEC_ENV_NOSCRIPTLOOP	2

#define VEC_ENV_NOBLOCK		4

#define VEC_ENV_NOTUPLE		8

#define VEC_ENV_NOSTRAIGHT	16	/* TCL_TYPE_NOSTRAIGHT : pas de
					 * programme en ligne droite */

#define VEC_ENV_NOLINEAR	32	/* TCL_TYPE_NOLINEAR : la voie
					 * complexe par l'arbre (TclTypeMEval) */

#define VEC_ENV_NONEST		64	/* TCL_TYPE_NONEST : pas de boucles
					 * imbriquées */

#define VEC_ENV_NOGRAPH		128	/* TCL_TYPE_NOGRAPH : pas de graphe pour
					 * un corps de lmap (v18n) */

typedef struct ValGuard {
    const TclType *tp;
    Tcl_Obj *value;
    const struct ValGuard *up;
} ValGuard;

typedef struct MNum {
    int isD;			/* 1 : d ; 0 : w ; < 0 : à lire ailleurs */
    union {
	Tcl_WideInt w;
	double d;
    };
} MNum;

enum {
    MN_CONST, MN_VAR, MN_NEG, MN_POS, MN_NOT, MN_ADD, MN_SUB, MN_MUL, MN_DIV,
    MN_MOD, MN_POW, MN_LT, MN_LE, MN_GT, MN_GE, MN_EQ, MN_NE, MN_AND, MN_OR,
    MN_COND, MN_FUNC,
    MN_ASSIGN, MN_SEQ		/* v18l : v = E (slot, a), a ; b (corps) */
};

enum {
    MF_ABS, MF_SQRT, MF_SIN, MF_COS, MF_TAN, MF_ASIN, MF_ACOS, MF_ATAN,
    MF_SINH, MF_COSH, MF_TANH, MF_EXP, MF_LOG, MF_LOG10, MF_FLOOR, MF_CEIL,
    MF_ROUND, MF_INT, MF_DOUBLE, MF_POWF, MF_ATAN2, MF_FMOD, MF_HYPOT,
    MF_MIN, MF_MAX,
    MF_INCR			/* v18l : vecIncr(v, n), l'incr d'un corps */
};

typedef struct MapFuncDesc {
    const char *name;
    int fn, minArgs, maxArgs;
} MapFuncDesc;

typedef struct MNode {
    int kind, a, b, c;		/* opérandes (rangs de noeuds) */
    int slot;			/* MN_VAR : rang de la variable */
    int fn, nargs, args[8];	/* MN_FUNC */
    MNum k;			/* MN_CONST */
} MNode;

typedef struct MProg {
    MNode *n;
    int nn, cap;
    Tcl_Obj **names;		/* les variables lues, dans l'ordre */
    int nnames, capNames;
    int bad;			/* hors du sous-ensemble */
    Tcl_Obj *badText;		/* v18n : la première partie hors du
				 * sous-ensemble, sous forme canonique (pour
				 * type map -report) ; NULL : opérations
				 * typées éteintes */
    Tcl_Obj *rawConst;		/* v18n : la première constante dont
				 * l'écriture n'est pas celle d'un résultat
				 * (0x1F, 1e3), ou NULL */
} MProg;

enum { CT_LEAF, CT_EMPTY, CT_BIN, CT_PRE };

typedef struct CTNode {
    unsigned char kind;
    int size;			/* descendants (le sous-arbre : les size
				 * nœuds qui suivent) */
    int off, len;		/* texte de la feuille, ou de l'opérateur,
				 * dans le réservoir */
} CTNode;

typedef struct CETree {
    size_t refCount;
    int n, cap;
    CTNode *node;
    char *pool;
    int plen, pcap;
} CETree;

/* le texte d'un nœud */
#define CT_TEXT(ct, i) ((ct)->pool + (ct)->node[i].off)

#define CT_LEN(ct, i) ((ct)->node[i].len)

/* le nœud qui suit le sous-arbre de i */
#define CT_NEXT(ct, i) ((i) + 1 + (ct)->node[i].size)

/* le fils gauche (CT_BIN : L), droit (R) d'un nœud ; le seul fils (CT_PRE) */
#define CT_L(ct, i) ((i) + 1)

#define CT_R(ct, i) CT_NEXT(ct, (i) + 1)

#define CT_X(ct, i) ((i) + 1)

#define M_EXACT ((Tcl_WideInt) 1 << 53)

typedef struct MLOp {
    int op, arg, n;		/* n : nombre d'arguments, ou cible d'un saut */
    MNum k;
} MLOp;

typedef struct MLProg {
    MLOp *ops;
    int nops, cap, depth, maxDepth, bad;
} MLProg;

/*
 * Programme sur des flottants seuls (le cas courant : des colonnes de
 * doubles) : la même expression en notation postfixe, évaluée sur une pile
 * de doubles, sans récursion. Admis quand chaque opération a un opérande
 * flottant (les variables, des doubles à l'exécution ; les constantes
 * entières seulement à côté d'un flottant), et que l'expression n'a ni
 * comparaison, ni ?:, ni fonction à résultat entier.
 */
enum {
    MD_VAR, MD_CONST, MD_ADD, MD_SUB, MD_MUL, MD_DIV, MD_POW, MD_NEG,
    MD_F1, MD_F2,
    MD_STORE, MD_POP		/* v18m : v = E ; a ; b (voie complexe) */
};

typedef struct MDOp {
    int op, arg;
    double k;
    Tcl_WideInt w;		/* constante du programme entier */
} MDOp;

typedef struct MDProg {
    MDOp *ops;
    int nops, cap, depth, maxDepth;
    int ok;
} MDProg;

/*
 * Le même programme sur un bloc d'éléments (le « résumé » le temps d'une
 * opération) : chaque instruction s'applique au bloc entier, colonne par
 * colonne. L'interprétation se paie une fois par bloc, et les boucles simples
 * se vectorisent. Résultat identique à MDRun, élément par élément : les mêmes
 * opérations, dans le même ordre, et un élément est marqué (bad) exactement
 * quand MDRun le refuserait, c'est-à-dire quand une opération donne un
 * résultat non fini (les refus de domaine de MDRun, racine d'un négatif,
 * log de 0, division par 0, donnent tous un résultat non fini).
 *
 * Le contrôle est différé : +, -, * et la négation gardent un opérande non
 * fini non fini (inf*0 donne nan), donc on ne vérifie qu'avant une opération
 * qui pourrait le rendre fini (/, **, fonctions) et à la fin.
 */
#define MD_BLK 256

/* 24/11 : -fold {s init} : le corps donne la nouvelle valeur de s */
typedef struct MapFold {
    Tcl_Obj *name;
    Tcl_Obj *init;
} MapFold;

/*
 * v17y : le relevé de type map (où est la falaise). Chaque appel au niveau
 * de l'utilisateur (type map, une boucle vectorisée) peut tenir un relevé :
 * les voies rapides y notent ce qu'elles ont fait, ou pourquoi elles se
 * sont retirées. type map -report varName ... le rend pour un appel ;
 * ::tcl::unsupported::mapreport on|off|clear|get l'agrège par lieu
 * d'appel. Sans relevé demandé : un pointeur NULL, rien d'autre.
 */
typedef struct MapRep {
    int depth;			/* l'appel de l'utilisateur qui le tient */
    int comp;			/* la composante en cours (-1 : le corps) */
    int ncomp;
    Tcl_Size elements;
    Tcl_Obj *inputs;		/* nom genre ... */
    Tcl_Obj *body;		/* une description par composante */
    const char *pass;
    Tcl_Obj *why;		/* pourquoi la voie rapide n'a pas servi */
    Tcl_WideInt blocks, elementwise, expr;
    Tcl_Obj *write;
    const char *prog;		/* v18m : la voie complexe : blocks, float,
				 * linear ou tree */
} MapRep;

/*
 * Le relevé global, par interpréteur : un dictionnaire par lieu d'appel
 * (procédure et ligne, ou fichier et ligne, ou le texte de la commande).
 */
typedef struct MapLog {
    int on;
    Tcl_Obj *d;			/* lieu -> statistiques */
} MapLog;

/* v18m : une petite réserve sur la pile pour les tableaux d'un appel
 * (au-delà : Tcl_Alloc) */
typedef struct MArena {
    union {
	char c[2048];
	double d;
	Tcl_WideInt w;
	void *p;
    } buf;
    size_t used;
} MArena;

#define VEC_IDX_MAXV 4

typedef struct VecIdx {
    int nv;
    Tcl_Obj *var[VEC_IDX_MAXV];
    Tcl_WideInt coef[VEC_IDX_MAXV];
    Tcl_WideInt c;
    int mod;			/* 0 ; 1 : modLit ; 2 : modVar */
    Tcl_WideInt modLit;
    Tcl_Obj *modVar;
} VecIdx;

typedef struct VecScriptEntry {
    Tcl_Size epoch;
    const char *why;		/* NULL : le corps se compile */
    MProg g;
    int root, asIs;
    int *written, *temp, *isInt;	/* par variable de g.names */
    Tcl_Obj *paths;		/* v18m : {vecP0 {a x} …}, ou NULL */
    VecIdx *pidx;		/* v18m, étape 3 : par chemin, l'indice
				 * analysé ({P IDX K}) ; nv = -1 : {a x} */
    Tcl_Size npaths;		/* v18m : les chemins, défaits une fois */
    Tcl_Obj **pvar, **pix;	/* par chemin : la variable, l'index */
    Tcl_WideInt *psub;		/* {P IDX K} : K, ou -1 */
    int *colOf;			/* par variable de g.names : son chemin, -1 */
    MLProg ml;			/* v18m : le corps en programme linéaire ... */
    int mlOK;
    MDProg dx;			/* ... et en programme flottant, s'il l'est */
    int dxOK;
    int nh;			/* v18m : les sous-calculs par blocs */
    MDProg *hp;			/* leurs programmes (slots du corps) */
    MDProg dres;		/* le résidu (slots nnames + h en plus) */
    int accW, accH, accOp;	/* résidu s = s op T : s, h, op ; accW -1 */
    int hDepth;			/* la pile la plus haute des hp */
} VecScriptEntry;

typedef struct VecSlot {
    Tcl_Obj *obj;		/* le corps (sans référence : vérifié) */
    Tcl_Namespace *ns;
    Tcl_Size epoch;
    char *text;
    Tcl_Size len;
    VecScriptEntry *ce;		/* l'entrée de la table, ou NULL */
    int form[2];		/* type map : 0 inconnu, 1 oui, 2 non */
    Tcl_Obj *fex[2], *ffv[2];
    int fassign[2];
    int fpure[2], ffresh[2];	/* MapExprPure de fex, une fois */
    Tcl_Obj *vdup[4];		/* v18m : les copies des listes de noms de
				 * la voie simple (reprises si le texte est
				 * le même) */
    int nestKnown;		/* v18m : la forme imbriquée lue ... */
    void *nest;			/* ... (VecNest), ou NULL */
    int pcallKnown;		/* v18m : l'appel d'une procédure lu ... */
    void *pcall;		/* ... (VecPCall), ou NULL */
    void *graph;		/* v18n : le graphe du corps de lmap
				 * (VecGraph), NULL inconnu, 1 : aucun */
} VecSlot;

enum { OPT_NONE = 0, OPT_SCALAR, OPT_EXCL, OPT_GROUP };

typedef struct TypedArg {
    Tcl_Obj *name;		/* nom du champ, tel qu'écrit (-index) */
    Tcl_Obj *local;		/* la variable locale (index) */
    Tcl_Obj *typeText;		/* texte du type (TclTypeDeclareTyped) */
    Tcl_Obj *defval;		/* ?= v */
    Tcl_Obj *defcmd;		/* ?= [cmd] : évalué dans la procédure */
    int isVar;			/* {var.T} : upvar */
    Tcl_Obj *varElem;		/* T de var.T, ou NULL */
    TclType *tp;		/* le type du champ (messages, défaut) */
    int allDefault;		/* produit dont tous les champs ont un défaut :
				 * l'argument absent prend ces défauts */
    int optKind;		/* OPT_* (v16q) */
    int isFlag;			/* OPT_SCALAR : {flag}-x */
    TclType *sub;		/* OPT_EXCL : la somme ; OPT_GROUP : le
				 * produit */
    Tcl_Obj *cache[2];		/* OPT_SCALAR : la valeur typée du défaut (ou
				 * 0) et de 1 (drapeau donné), partagées */
    size_t cacheGen;		/* génération des types de ce cache */
    TclType *ctp;		/* v16s : le type du champ, résolu (typeText) */
    size_t ctpGen;		/* ... pour cette génération des types */
    Tcl_Size lidx;		/* v16s : l'indice de la locale compilée (à
				 * vérifier par son nom), ou -1 */
    Tcl_Obj *lname;		/* ... et l'objet nom vu à cet indice (une
				 * référence : l'égalité des pointeurs suffit) */
    Tcl_Size group;		/* v16y : {T}nom... : mots par répétition (les
				 * champs d'un produit, sinon 1) ; 0 : pas
				 * variadique */
    int vmin;			/* ... au moins une répétition (sans ?=) */
} TypedArg;

/* Un mot d'option reconnu à l'appel. */
typedef struct OptEntry {
    Tcl_Obj *opt;		/* "-ascii" */
    Tcl_Size arg;		/* le champ de la signature */
    Tcl_Size variant;		/* EXCL : la variante ; GROUP : la variante du
				 * champ somme, sinon -1 */
    Tcl_Size gfield;		/* GROUP : le champ du produit, sinon -1 */
    Tcl_Size dep;		/* EXCL : champ « -x » de la variante produit
				 * (option dépendante), sinon -1 */
    int nvals;			/* mots pris après l'option */
    int byName;			/* -mode ascii : la valeur nomme la variante */
    int isFlag;
} OptEntry;

typedef struct TclTypedSig {
    size_t refCount;
    Tcl_Size n;			/* -1 : liste d'arguments classique */
    TypedArg *a;
    int rest;			/* le dernier champ est {list...}args */
    int restDict;		/* 17 déc. : ... ou {dict...}args (des paires) */
    Tcl_Size npos;		/* champs positionnels (sans le reste) */
    Tcl_Size *pos;		/* leurs indices */
    Tcl_Size nopts;		/* mots d'option */
    OptEntry *opts;
    Tcl_Obj *optList;		/* -a, -b or -c (messages) */
    Tcl_Obj *argsText;		/* la signature, canonique */
    Tcl_Obj *retText;		/* le type de retour, ou NULL */
    int unfold;			/* v16r : {*}T (1, une liste), {**}T (2, un
				 * dict) : le résultat est rendu déplié */
    TclType *retTp;		/* v16s : retText résolu ... */
    size_t retGen;		/* ... pour cette génération des types */
    Tcl_Obj *usage;		/* p ?dx? ?dy? */
    Tcl_Obj **locals;		/* v16s : les noms des locales des champs */
    Tcl_Size vpos;		/* v16y : le champ variadique {T}nom...,
				 * indice dans pos[], ou -1 */
    void *slp;			/* v18m : le programme en ligne droite du
				 * corps (SLProg), ou NULL */
    int slBusy;			/* v18m : en cours de compilation (un appel
				 * récursif n'est pas développé) */
} TclTypedSig;

MODULE_SCOPE TypeData *
TclTypeGetData(Tcl_Interp *interp);
MODULE_SCOPE char *
TclTypeDupStr(const char *s, Tcl_Size len);
MODULE_SCOPE TclType *
TclTypeNewType(TypeData *d, TclTypeKind kind, const char *name);
MODULE_SCOPE void
TclTypeLambdasFlush(TypeData *d);
MODULE_SCOPE const char *
TclTypeMemberName(const TclType *tp, Tcl_Size i);
MODULE_SCOPE int
TclTypeLiteralFits(Tcl_Obj *literal, const TclType *tp);
MODULE_SCOPE int
TclTypeVariantIncludesType(const TclTypeField *fa, const TclType *b, int depth);
MODULE_SCOPE int
TclTypeIncludesD(const TclType *a, const TclType *b, int depth);
MODULE_SCOPE int
TclTypeVariantIncludes(const TclTypeField *fa, const TclTypeField *fb);
MODULE_SCOPE int
TclTypeIsIntegerValue(Tcl_Obj *v);
MODULE_SCOPE int
TclTypePopcountCmd(
    TCL_UNUSED(void *),
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeBitlenCmd(
    TCL_UNUSED(void *),
    Tcl_Interp *interp,
    Tcl_Size objc,
    Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeVariantAccepts(const TclTypeField *f, Tcl_Obj *v, const ValGuard *up);
MODULE_SCOPE void
TclTypeSumFormError(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value);
MODULE_SCOPE int
TclTypeValidateG(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value,
	int variantHint, int *variantOut, const ValGuard *up);
MODULE_SCOPE int
TclTypeInhabited(const TclType *tp, const TclType **stack, int depth);
MODULE_SCOPE int
TclTypeDuplicateName(const TclTypeField *fields, Tcl_Size n);
MODULE_SCOPE void
TclTypeSortVariants(TclTypeField *f, Tcl_Size n);
MODULE_SCOPE Tcl_Obj *
TclTypeFindRule(TypeData *d, const char *from, const char *to);
MODULE_SCOPE const TclTypesOpsApi tclTypeTypesOpsApi;
MODULE_SCOPE int
TclTypesTypeIncludes(const TclType *u, const TclType *t, int depth);
MODULE_SCOPE TclType *
TclTypeParseTypeOrVariant(Tcl_Interp *interp, const char *tt, Tcl_Size tl);
MODULE_SCOPE int
TclTypeParsesQuietly(Tcl_Interp *interp, const char *tt, Tcl_Size tl);
MODULE_SCOPE Tcl_Size
TclTypeSumLiteralIndex(const TclType *tp, Tcl_Obj *name);
MODULE_SCOPE int
TclTypeHasVariantRule(Tcl_Interp *interp, TclType *sum, int from, int to);
MODULE_SCOPE int
TclTypeCCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]);
MODULE_SCOPE void
TclTypeCopyInto(TclType *into, const TclType *res);
MODULE_SCOPE int
TclTypeLinkRepr(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr);
MODULE_SCOPE int
TclTypeCheckRefs(
    Tcl_Interp *interp,
    const char *what,
    const char *expr,
    Tcl_Obj *vis);
MODULE_SCOPE int
TclTypeBinReprBody(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr);
MODULE_SCOPE int
TclTypeBinRepr(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr);
MODULE_SCOPE int
TclTypeBinaryCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]);
MODULE_SCOPE Tcl_Size
TclTypeLocalWords(Tcl_Obj *word, Tcl_Obj **words, Tcl_Obj **subject, TclObjVec *keep);
MODULE_SCOPE int
TclTypeMayOverlap(const TclType *a, const TclType *b, int depth);
MODULE_SCOPE int
TclTypeCanonDisjoint(const TclType *a, const TclType *b);
MODULE_SCOPE void
TclTypeDefText(const TclType *tp, int top, Tcl_DString *ds);
MODULE_SCOPE const MapFuncDesc tclTypeMapFuncs[];
MODULE_SCOPE int
TclTypeMIdent(char c);
MODULE_SCOPE void
TclTypeCTRelease(CETree *ct);
MODULE_SCOPE int
TclTypeCTIsOp(const CETree *ct, int i, const char *op);
MODULE_SCOPE CETree *
TclTypeCTOfTokens(Tcl_Interp *interp, Tcl_Token *t);
MODULE_SCOPE CETree *
TclTypeCTOfText(Tcl_Interp *interp, const char *s, Tcl_Size len);
MODULE_SCOPE Tcl_Obj *
TclTypeCTToList(const CETree *ct, int i);
MODULE_SCOPE int
TclTypeMParse(MProg *g, const char *text, int stmts);
MODULE_SCOPE int
TclTypeMName(const char *s, Tcl_Size len);
MODULE_SCOPE int
TclTypeMEval(const MProg *g, int i, const MNum *vars, MNum *out);
MODULE_SCOPE void
TclTypeMLCompile(const MProg *g, int i, MLProg *p);
MODULE_SCOPE int
TclTypeMLRun(const MLProg *p, MNum *vars);
MODULE_SCOPE void
TclTypeMLFree(MLProg *p);
MODULE_SCOPE int
TclTypeMDType(const MProg *g, int i);
MODULE_SCOPE void
TclTypeMDCompile(const MProg *g, int i, MDProg *d);
MODULE_SCOPE int
TclTypeMDXRun(const MDProg *d, double *vars);
MODULE_SCOPE void
TclTypeMHoistFind(const MProg *g, int i, const int *written, int *hmap, int *nh,
	int max);
MODULE_SCOPE void
TclTypeMDCompileH(const MProg *g, int i, MDProg *d, const int *hmap, int base);
MODULE_SCOPE void
TclTypeMDRunBlock(const MDProg *d, double *const *cols, const MNum *vals, int nb,
	double *scratch, unsigned char *bad, double *out);
MODULE_SCOPE void
TclTypeMProgFree(MProg *g);
MODULE_SCOPE int
TclTypeMNumOf(Tcl_Obj *o, MNum *out);
MODULE_SCOPE void
TclTypePredProgFree(TclType *tp);
MODULE_SCOPE int
TclTypePredCheck(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *value);
MODULE_SCOPE int
TclTypeDefForms(Tcl_Interp *interp, TypeData *d, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE void
TclTypeMapRepFree(MapRep *r);
MODULE_SCOPE int tclTypeMapLogAny;
MODULE_SCOPE void
TclTypeMapLogAdd(Tcl_Interp *interp, MapLog *l, const char *what, const MapRep *r,
	const char *declined);
MODULE_SCOPE MapLog *
TclTypeMapRepEnter(Tcl_Interp *interp, MapRep *r, MapRep **savePtr, int want);
MODULE_SCOPE void
TclTypeMapRepLeave(MapRep *save);
MODULE_SCOPE int
TclTypeMapUser(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeMapReportObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeMapList(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[],
	const MapFold *fold);
MODULE_SCOPE int
TclTypeVecLastObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeMFresh(const MProg *g, int i);
MODULE_SCOPE int
TclTypeVecEnv(int which);
MODULE_SCOPE int
TclTypeMCanonText(Tcl_Obj *o);
MODULE_SCOPE VecSlot *
TclTypeVecSlotOf(Tcl_Interp *interp, Tcl_Obj *bodyObj);
MODULE_SCOPE int
TclTypeVecCellNum(const unsigned char *q, int ckind, int csize, MNum *out);
MODULE_SCOPE int
TclTypeStorageObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeScriptProfileObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeVecPlainVar(Tcl_Interp *interp, Tcl_Obj *name);
MODULE_SCOPE int
TclTypeVecForObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeVecLoopObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeIsValueTest(Tcl_Interp *interp, Tcl_Obj *typeObj, Tcl_Obj *valueObj,
	int *resultPtr);
MODULE_SCOPE int
TclTypeIsValueObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeIsOpObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE Tcl_Obj *
TclTypeScalarProductPlain(TclType *tp, Tcl_Obj *valueObj);
MODULE_SCOPE Tcl_Obj *
TclTypeScalarProductQuick(Tcl_Interp *interp, TclType *tp, Tcl_Obj *valueObj);
MODULE_SCOPE int
TclTypeDeclareTyped(Tcl_Interp *interp, Tcl_Obj *typeObj, Tcl_Obj *valueObj,
	int mayOwn, Tcl_Obj **typedPtr);
MODULE_SCOPE int
TclTypeDeclareTypedTp(Tcl_Interp *interp, TclType *tp, Tcl_Obj *typeObj,
	Tcl_Obj *valueObj, int mayOwn, Tcl_Obj **typedPtr);
MODULE_SCOPE int
TclTypeDeclareObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE Tcl_Obj *
TclTypeDeepContent(Tcl_Obj *obj);
MODULE_SCOPE int
TclTypeAbiObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeContentObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeMetaCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeCanonicCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeParseCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]);
MODULE_SCOPE void
TclTypeDecrIf(Tcl_Obj *o);
MODULE_SCOPE int
TclTypeCastWordUnfold(Tcl_Interp *interp, Tcl_Obj *word);
MODULE_SCOPE Var *
TclTypeFieldVar(Tcl_Interp *interp, TypedArg *a);
MODULE_SCOPE void
TclTypeSetRet(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Obj *out);
MODULE_SCOPE void
TclTypeSLFreeAny(void *p);
MODULE_SCOPE int
TclTypeSHOperands(Tcl_Token *op, Tcl_Token *end, Tcl_Token **ops, int max);
MODULE_SCOPE Tcl_Obj *
TclTypeSHTreeText(Tcl_Interp *interp, Tcl_Obj *t, int bare);
MODULE_SCOPE Tcl_Obj *
TclTypeCEParseTok(Tcl_Interp *interp, Tcl_Token *t, int bare, int depth);
MODULE_SCOPE int
TclTypeExprParseObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeCEFormat(Tcl_Interp *interp, Tcl_Obj *t, Tcl_Obj *out, int bare, int depth);
MODULE_SCOPE int
TclTypeExprLiteralObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeExprFormatObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeStraightObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE void
TclTypeVecPCallFree(void *pv);
MODULE_SCOPE int
TclTypeVecPCallForm(Tcl_Interp *interp, const char *body, Tcl_Size len);
MODULE_SCOPE int
TclTypeVecProcLoop(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE void
TclTypeVecGraphFreeAny(void *pv);
MODULE_SCOPE int
TclTypeVecGraphForm(Tcl_Interp *interp, const char *body, Tcl_Size len,
	int isLmap);
MODULE_SCOPE int
TclTypeVecGraphLoop(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeProcCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]);
MODULE_SCOPE int
TclTypeCallCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]);

#endif /* TCLTYPESLOCAL_H */
