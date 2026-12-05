/*
 * tclTypeStraight.c --
 *
 *	Le programme en ligne droite des procédures typées, le graphe de forme,
 *	les voies « procs » et « graph » (corps de lmap, plis de foreach).
 *	TIP « Optimisations ».
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclTypesInt.h"
#include "tclCompile.h"
#include "tclTomMath.h"
#include <ctype.h>
#include <stddef.h>
#include <math.h>
#include "tclTypesLocal.h"

/*
 * v18m : le programme en ligne droite d'un corps-expression pur. Une
 * procédure typée dont le corps est une seule expression, un tuple (ou des
 * tuples imbriqués) dont la forme est celle du type de retour, une liste en
 * cases de longueur fixe faite de flottants, et dont les feuilles sont des
 * calculs en flottants sur $P(i.chemin) (P un paramètre typé en cases,
 * chemin littéral) et sur des paramètres {double} : chaque feuille devient
 * un programme MD (celui de type map). À l'appel (tclProc.c,
 * TclNRInterpProcCore), avant la liaison si les mots sont déjà typés
 * (TclTypedProcStraightArgs), sinon après, les entrées sont lues dans
 * les cases, les feuilles calculées en doubles, et le résultat écrit dans
 * des cases neuves : ni objet entre les deux, ni retour par le texte. Au
 * moindre écart (une entrée qui n'est pas dans ses cases, un rang hors de
 * la liste, un résultat non fini, une trace d'exécution) : rien n'est fait,
 * le corps s'exécute comme avant (il est pur : rien à défaire).
 */

typedef struct SLInput {
    Tcl_Size arg;		/* le champ de la signature */
    int cell;			/* 1 : $P(i.chemin) ; 0 : un {double} */
    Tcl_Size idx;		/* le rang dans la liste */
    size_t off;			/* le décalage dans la case */
    int size;			/* 8 ou 4 octets */
    TclCompactLayout *lay;	/* la disposition attendue (du type), ou
				 * NULL : seulement en objets */
    char *path;			/* (pour dédoublonner) */
    int npix;			/* v18m : le même chemin en rangs (champs par
				 * leur position), pour une valeur en objets */
    Tcl_Size pix[16];
} SLInput;

typedef struct SLLeaf {
    MDProg d;			/* (plus utilisé depuis le partage) */
    int nvars;
    int *map;
    int root;			/* v18m : le nœud qui donne la feuille */
} SLLeaf;

/*
 * v18m : les feuilles partagent leurs calculs. Toutes les feuilles sont
 * compilées dans un seul graphe de nœuds (numérotation des valeurs) : un
 * nœud identique (même opération, mêmes opérandes) n'est créé qu'une fois,
 * et calculé une fois à l'exécution, dans l'ordre de création. + et * sont
 * commutatifs au bit près (IEEE 754) : leurs opérandes sont rangés. Le
 * résultat de chaque feuille est celui de l'arbre (mêmes opérations, même
 * ordre) ; les mêmes nœuds refusent (non fini, division par zéro...).
 */
typedef struct SLNode {
    int op;			/* MD_VAR (a : l'entrée), MD_CONST (k),
				 * MD_NEG, MD_ADD... MD_POW, MD_F1, MD_F2 */
    int fn;			/* MD_F1, MD_F2 : la fonction */
    int a, b;			/* les opérandes (nœuds) */
    double k;
} SLNode;

typedef struct SLProg {
    Tcl_Obj *body;		/* le corps compilé (tenu) */
    size_t gen;			/* la génération des types */
    int ok;
    const char *why;		/* sinon, pourquoi */
    Tcl_Obj *whyLeaf;		/* la feuille refusée, ou NULL */
    TclType *retTp;
    Tcl_Size nelem;		/* éléments du résultat */
    int nin, capIn;
    SLInput *in;
    int nleaf, capLeaf;
    SLLeaf *leaf;
    int nal;			/* v18m : les noms d'une affectation par
				 * tuples ((a,b,c),…) = $m : un nom, un champ
				 * de la signature et son chemin (i.j) */
    char *alName[64], *alPath[64];
    Tcl_Size alArg[64];
    int cells;			/* v18m : 1 le résultat écrit en cases ; 0 en
				 * listes, puis le retour typé ordinaire */
    int nshape, capShape;	/* la forme du tuple rendu : -n un tuple de n
				 * morceaux, k >= 0 la feuille k */
    int *shape;
    int nnode, capNode;		/* v18m : le graphe partagé des feuilles */
    SLNode *node;
    int nops;			/* ... ses opérations (ni entrée ni
				 * constante), pour le rapport */
    int nlet;			/* v18m : les affectations de confort
				 * (x = E ; (p,q) = (E1, E2)) : un nom pour
				 * une valeur (un nœud, ou les nœuds d'une
				 * structure), sans variable à l'exécution */
    char *letName[64];
    struct SLVal *letVal[64];
    TclType *alT[64];		/* le type au chemin de chaque nom de motif
				 * (un double, ou une sous-structure) */
    int ndep, capDep;		/* v18m : les procédures développées (et
				 * celles qu'elles développent), à revérifier
				 * à chaque appel */
    struct SLDep *dep;
    Tcl_Namespace *cns;		/* (compilation : l'espace de noms de la
				 * procédure, la profondeur de développement) */
    int cdepth;
    Tcl_HashTable nodeHash;	/* (compilation : un nœud, par son opération
				 * et ses opérandes) */
    int nodeHashInit;
} SLProg;

/* une valeur à la compilation : un flottant (n == 1, t NULL ou double) ou
 * une structure de forme fixe (t), par les nœuds de ses feuilles, dans
 * l'ordre (listes par rang, produits par champ) */
typedef struct SLVal {
    TclType *t;
    int typed;			/* 1 : la valeur porte le type t (un
				 * paramètre, $P(chemin), le résultat d'un
				 * appel, un nom affecté d'une telle valeur) ;
				 * 0 : une liste nue (une partie d'un motif) */
    int n;
    int *nodes;
} SLVal;

typedef struct SLDep {
    Tcl_Obj *name;		/* le nom écrit */
    Namespace *ns;		/* l'espace de noms où il se résout (tenu) */
    Command *cmd;		/* la commande trouvée (tenue), ou NULL */
    Tcl_Size epoch;
} SLDep;

static void
SLValFree(SLVal *v)
{
    if (v != NULL) {
	if (v->nodes != NULL) {
	    Tcl_Free(v->nodes);
	}
	Tcl_Free(v);
    }
}

static void
SLFree(SLProg *p)
{
    int k;

    if (p == NULL) {
	return;
    }
    TclTypeDecrIf(p->body);
    TclTypeDecrIf(p->whyLeaf);
    for (k = 0; k < p->nal; k++) {
	Tcl_Free(p->alName[k]);
	Tcl_Free(p->alPath[k]);
    }
    if (p->shape != NULL) {
	Tcl_Free(p->shape);
    }
    for (k = 0; k < p->nin; k++) {
	if (p->in[k].path != NULL) {
	    Tcl_Free(p->in[k].path);
	}
    }
    if (p->in != NULL) {
	Tcl_Free(p->in);
    }
    for (k = 0; k < p->nleaf; k++) {
	if (p->leaf[k].d.ops != NULL) {
	    Tcl_Free(p->leaf[k].d.ops);
	}
	if (p->leaf[k].map != NULL) {
	    Tcl_Free(p->leaf[k].map);
	}
    }
    if (p->leaf != NULL) {
	Tcl_Free(p->leaf);
    }
    if (p->node != NULL) {
	Tcl_Free(p->node);
    }
    for (k = 0; k < p->nlet; k++) {
	Tcl_Free(p->letName[k]);
	SLValFree(p->letVal[k]);
    }
    if (p->nodeHashInit) {
	Tcl_DeleteHashTable(&p->nodeHash);
    }
    for (k = 0; k < p->ndep; k++) {
	Tcl_DecrRefCount(p->dep[k].name);
	TclNsDecrRefCount(p->dep[k].ns);
	if (p->dep[k].cmd != NULL) {
	    TclCleanupCommandMacro(p->dep[k].cmd);
	}
    }
    if (p->dep != NULL) {
	Tcl_Free(p->dep);
    }
    Tcl_Free(p);
}

static void
SLTrim(const char **s, const char **e)
{
    while (*s < *e && isspace(UCHAR(**s))) {
	(*s)++;
    }
    while (*e > *s && isspace(UCHAR((*e)[-1]))) {
	(*e)--;
    }
}

static int SLInputOf(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p,
	Tcl_Size arg, const char *path, Tcl_Size plen);
static Tcl_Size SLArgOf(TclTypedSig *sig, const char *name, Tcl_Size len);
static int SLLeafAddNode(SLProg *p, int node);
static int SLCallCore(Tcl_Interp *interp, SLProg *p, Tcl_Obj *nameObj,
	int nargs, SLVal *args, SLVal *out);
struct SLShape;
static int SHWhole(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p,
	struct SLShape *sh, int x, SLVal *v);
static int SLNodeGet(SLProg *p, int op, int fn, int a, int b, double k);
static SLProg *SLGet(Tcl_Interp *interp, TclTypedSig *sig,
	Tcl_Obj *bodyPtr, Tcl_Namespace *ns, size_t gen, int depth);
static int SLFlatSize(const TclType *t, int depth);
static int SLAllPlain(const TclType *t, int depth);
static int SLCount(const TclType *t);
static TclType *SLChild(const TclType *t, int k);
static int SLSameShape(const TclType *a, const TclType *b, int depth);
static TclType *SLTypeAt(TclType *t, const char *path, Tcl_Size len,
	int *offPtr);

static void
SLShapePush(SLProg *p, int v)
{
    if (p->nshape == p->capShape) {
	p->capShape = p->capShape ? 2 * p->capShape : 32;
	p->shape = (int *) Tcl_Realloc(p->shape, p->capShape * sizeof(int));
    }
    p->shape[p->nshape++] = v;
}

/* le tuple rendu en listes de doubles, d'après la forme */
static Tcl_Obj *
SLBuild(const SLProg *p, const double *out, int *pos)
{
    int v = p->shape[(*pos)++], k;
    Tcl_Obj *l;

    if (v >= 0) {
	return Tcl_NewDoubleObj(out[v]);
    }
    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < -v; k++) {
	Tcl_ListObjAppendElement(NULL, l, SLBuild(p, out, pos));
    }
    return l;
}

/* v18m : les feuilles de v à la place de type t (même forme), avec la
 * forme du tuple rendu */
static int
SLPushVal(SLProg *p, const TclType *t, const SLVal *v, int *i)
{
    int k, n;

    if (t->kind == TCLT_DOUBLE) {
	if (*i >= v->n) {
	    return 0;
	}
	SLShapePush(p, p->nleaf);
	return SLLeafAddNode(p, v->nodes[(*i)++]);
    }
    n = SLCount(t);
    SLShapePush(p, -n);
    for (k = 0; k < n; k++) {
	if (!SLPushVal(p, SLChild(t, k), v, i)) {
	    return 0;
	}
    }
    return 1;
}

/* l'entrée (champ arg, chemin path ou NULL) : son rang dans p->in, créée au
 * besoin ; -1 si elle ne se lit pas en ligne droite */
static int
SLInputOf(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, Tcl_Size arg,
	const char *path, Tcl_Size plen)
{
    TclType *tp = TclAnnotTypeOf(interp, sig->a[arg].typeText);
    SLInput in;
    int k;

    if (tp == NULL) {
	Tcl_ResetResult(interp);
	return -1;
    }
    for (k = 0; k < p->nin; k++) {
	if (p->in[k].arg == arg && (path == NULL ? p->in[k].path == NULL
		: (p->in[k].path != NULL
		&& (Tcl_Size) strlen(p->in[k].path) == plen
		&& memcmp(p->in[k].path, path, (size_t) plen) == 0))) {
	    return k;
	}
    }
    memset(&in, 0, sizeof(in));
    in.arg = arg;
    if (path == NULL) {
	if (tp->kind != TCLT_DOUBLE) {
	    return -1;
	}
    } else {
	const char *names[16];
	char buf[128];
	int nn = 0, isFlt;
	Tcl_Size i = 0;
	char *q;

	if (tp->kind == TCLT_PRODUCT && plen > 0
		&& (size_t) plen < sizeof(buf)) {
	    /* v18m : un produit ({cplx}z : z(re)) : en objets, ses champs
	     * par leur position, niveau par niveau */
	    TclType *t = tp;

	    memcpy(buf, path, (size_t) plen);
	    buf[plen] = '\0';
	    names[nn++] = buf;
	    for (q = buf; *q; q++) {
		if (*q == '.') {
		    if (nn == 16) {
			return -1;
		    }
		    *q = '\0';
		    names[nn++] = q + 1;
		}
	    }
	    in.lay = NULL;
	    in.npix = 0;
	    for (k = 0; k < nn; k++) {
		Tcl_Size j = 0;

		if (t->kind == TCLT_PRODUCT) {
		    for (j = 0; j < t->nfields; j++) {
			if (strcmp(Tcl_GetString(t->fields[j].name), names[k])
				== 0) {
			    break;
			}
		    }
		    if (j == t->nfields) {
			return -1;
		    }
		    in.pix[in.npix++] = j;
		    t = t->fields[j].type;
		} else if (t->kind == TCLT_LIST) {
		    const char *z = names[k];

		    if (!isdigit(UCHAR(*z)) || (z[0] == '0' && z[1] != '\0')) {
			return -1;
		    }
		    for (; *z; z++) {
			if (!isdigit(UCHAR(*z)) || j > 100000000) {
			    return -1;
			}
			j = j * 10 + (*z - '0');
		    }
		    if (t->arity > 0 && j >= t->arity) {
			return -1;
		    }
		    in.pix[in.npix++] = j;
		    t = t->elem;
		} else {
		    return -1;
		}
		if (t == NULL) {
		    return -1;
		}
	    }
	    if (t->kind != TCLT_DOUBLE) {
		return -1;
	    }
	    in.cell = 1;
	    in.path = (char *) Tcl_Alloc((size_t) plen + 1);
	    memcpy(in.path, path, (size_t) plen);
	    in.path[plen] = '\0';
	    goto add;
	}
	if (tp->kind != TCLT_LIST || tp->elem == NULL
		|| plen == 0 || (size_t) plen >= sizeof(buf)) {
	    return -1;
	}
	/* v18m : en cases si le type le permet ; sinon (ou si la valeur
	 * n'y est pas) en objets, par le chemin en rangs */
	in.lay = TclCompactLayoutOf(tp->elem);
	memcpy(buf, path, (size_t) plen);
	buf[plen] = '\0';
	names[nn++] = buf;
	for (q = buf; *q; q++) {
	    if (*q == '.') {
		if (nn == 16) {
		    return -1;
		}
		*q = '\0';
		names[nn++] = q + 1;
	    }
	}
	/* le rang : des chiffres, sans zéro de tête */
	q = buf;
	if (!isdigit(UCHAR(*q)) || (q[0] == '0' && q[1] != '\0')) {
	    return -1;
	}
	for (; *q; q++) {
	    if (!isdigit(UCHAR(*q)) || i > 100000000) {
		return -1;
	    }
	    i = i * 10 + (*q - '0');
	}
	for (k = 1; k < nn; k++) {
	    if (*names[k] == '\0') {
		return -1;
	    }
	}
	if (tp->arity > 0 && i >= tp->arity) {
	    return -1;
	}
	if (in.lay != NULL && !(TclCompactLeafOff(tp->elem, nn - 1, names + 1,
		&in.off, &isFlt, &in.size) && isFlt)) {
	    in.lay = NULL;
	}
	{
	    /* le chemin en rangs, et la feuille : un flottant */
	    TclType *t = tp->elem;

	    in.npix = 0;
	    in.pix[in.npix++] = i;
	    for (k = 1; k < nn; k++) {
		if (in.npix == 16) {
		    return -1;
		}
		if (t->kind == TCLT_LIST) {
		    const char *z = names[k];
		    Tcl_Size j = 0;

		    if (!isdigit(UCHAR(*z)) || (z[0] == '0' && z[1] != '\0')) {
			return -1;
		    }
		    for (; *z; z++) {
			if (!isdigit(UCHAR(*z)) || j > 100000000) {
			    return -1;
			}
			j = j * 10 + (*z - '0');
		    }
		    if (t->arity > 0 && j >= t->arity) {
			return -1;
		    }
		    in.pix[in.npix++] = j;
		    t = t->elem;
		} else if (t->kind == TCLT_PRODUCT) {
		    Tcl_Size f;

		    for (f = 0; f < t->nfields; f++) {
			if (strcmp(Tcl_GetString(t->fields[f].name), names[k])
				== 0) {
			    break;
			}
		    }
		    if (f == t->nfields) {
			return -1;
		    }
		    in.pix[in.npix++] = f;
		    t = t->fields[f].type;
		} else {
		    return -1;
		}
		if (t == NULL) {
		    return -1;
		}
	    }
	    if (t->kind != TCLT_DOUBLE) {
		return -1;
	    }
	}
	in.cell = 1;
	in.idx = i;
	in.path = (char *) Tcl_Alloc((size_t) plen + 1);
	memcpy(in.path, path, (size_t) plen);
	in.path[plen] = '\0';
    }
  add:
    if (p->nin == p->capIn) {
	p->capIn = p->capIn ? 2 * p->capIn : 16;
	p->in = (SLInput *) Tcl_Realloc(p->in, p->capIn * sizeof(SLInput));
    }
    p->in[p->nin] = in;
    return p->nin++;
}

/* le champ de la signature dont la locale s'appelle name, ou -1 */
static Tcl_Size
SLArgOf(TclTypedSig *sig, const char *name, Tcl_Size len)
{
    Tcl_Size k, l;

    for (k = 0; k < sig->n; k++) {
	const TypedArg *a = &sig->a[k];
	const char *t;

	if (a->local == NULL || a->isVar || a->optKind != OPT_NONE
		|| a->group != 0) {
	    continue;
	}
	t = Tcl_GetStringFromObj(a->local, &l);
	if (l == len && memcmp(t, name, (size_t) len) == 0) {
	    return k;
	}
    }
    return -1;
}

/* une feuille : $P(chemin) et $d remplacés par $slK, puis le programme */

/* Le nœud (op, fn, a, b, k) : l'existant s'il y en a un, sinon un nouveau. */
static int
SLNodeGet(SLProg *p, int op, int fn, int a, int b, double k)
{
    int i;

    if ((op == MD_ADD || op == MD_MUL) && a > b) {
	int t = a;			/* commutatifs au bit près */

	a = b;
	b = t;
    }
    {
	/* le nœud identique, par une table de hachage (clé : six entiers,
	 * l'opération, la fonction, les opérandes, la constante) */
	int key[6], isNew;
	Tcl_HashEntry *h;

	memset(key, 0, sizeof(key));
	key[0] = op;
	key[1] = fn;
	key[2] = a;
	key[3] = b;
	memcpy(key + 4, &k, sizeof(double));
	if (!p->nodeHashInit) {
	    Tcl_InitHashTable(&p->nodeHash, 6);
	    p->nodeHashInit = 1;
	}
	h = Tcl_CreateHashEntry(&p->nodeHash, (char *) key, &isNew);
	if (!isNew) {
	    return PTR2INT(Tcl_GetHashValue(h));
	}
	Tcl_SetHashValue(h, INT2PTR(p->nnode));
	i = p->nnode;
    }
    (void) i;
    if (p->nnode == p->capNode) {
	p->capNode = p->capNode ? 2 * p->capNode : 64;
	p->node = (SLNode *) Tcl_Realloc(p->node,
		p->capNode * sizeof(SLNode));
    }
    p->node[p->nnode].op = op;
    p->node[p->nnode].fn = fn;
    p->node[p->nnode].a = a;
    p->node[p->nnode].b = b;
    p->node[p->nnode].k = k;
    if (op != MD_VAR && op != MD_CONST) {
	p->nops++;
    }
    return p->nnode++;
}

/* Le graphe sur les entrées in : val[] (nnode doubles). 0 : un nœud refuse,
 * comme MDRun (non fini, division par zéro, racine d'un négatif...). */
static int
SLNodesRun(const SLProg *p, const double *in, double *val)
{
    int i;

    for (i = 0; i < p->nnode; i++) {
	const SLNode *n = &p->node[i];
	double x, y, r;

	switch (n->op) {
	case MD_VAR:
	    val[i] = in[n->a];
	    continue;
	case MD_CONST:
	    val[i] = n->k;
	    continue;
	case MD_NEG:
	    val[i] = -val[n->a];
	    continue;
	case MD_F1:
	    x = val[n->a];
	    switch (n->fn) {
	    case MF_ABS: r = fabs(x); break;
	    case MF_SQRT: if (x < 0) return 0; r = sqrt(x); break;
	    case MF_SIN: r = sin(x); break;
	    case MF_COS: r = cos(x); break;
	    case MF_TAN: r = tan(x); break;
	    case MF_ASIN: r = asin(x); break;
	    case MF_ACOS: r = acos(x); break;
	    case MF_ATAN: r = atan(x); break;
	    case MF_SINH: r = sinh(x); break;
	    case MF_COSH: r = cosh(x); break;
	    case MF_TANH: r = tanh(x); break;
	    case MF_EXP: r = exp(x); break;
	    case MF_LOG: if (x <= 0) return 0; r = log(x); break;
	    case MF_LOG10: if (x <= 0) return 0; r = log10(x); break;
	    case MF_FLOOR: r = floor(x); break;
	    case MF_CEIL: r = ceil(x); break;
	    default: r = x; break;		/* double() */
	    }
	    break;
	case MD_F2:
	    x = val[n->a];
	    y = val[n->b];
	    switch (n->fn) {
	    case MF_POWF: r = pow(x, y); break;
	    case MF_ATAN2: r = atan2(x, y); break;
	    case MF_FMOD: if (y == 0.0) return 0; r = fmod(x, y); break;
	    default: r = hypot(x, y); break;
	    }
	    break;
	default:
	    x = val[n->a];
	    y = val[n->b];
	    switch (n->op) {
	    case MD_ADD: r = x + y; break;
	    case MD_SUB: r = x - y; break;
	    case MD_MUL: r = x * y; break;
	    case MD_DIV: if (y == 0.0) return 0; r = x / y; break;
	    default: r = pow(x, y); break;
	    }
	    break;
	}
	if (isnan(r) || isinf(r)) {
	    return 0;
	}
	val[i] = r;
    }
    return 1;
}

/* v18m : une feuille donnée par son nœud (une structure placée entière) */
static int
SLLeafAddNode(SLProg *p, int node)
{
    SLLeaf *lf;

    if (p->nleaf == p->capLeaf) {
	p->capLeaf = p->capLeaf ? 2 * p->capLeaf : 16;
	p->leaf = (SLLeaf *) Tcl_Realloc(p->leaf,
		p->capLeaf * sizeof(SLLeaf));
    }
    lf = &p->leaf[p->nleaf++];
    memset(lf, 0, sizeof(*lf));
    lf->root = node;
    return 1;
}

/*
 * v18m : les valeurs à la compilation (SLVal) et le développement des
 * procédures typées appelées dans le corps, [f ARG ...] : la procédure f,
 * elle-même en ligne droite, est recopiée dans le graphe de l'appelant (ses
 * entrées remplacées par les nœuds des arguments), sans appel à
 * l'exécution. Le sens du corps est gardé : f résolue comme le corps la
 * résoudrait (l'espace de noms de la procédure), chaque argument accepté
 * par la liaison de f (le type même du champ pour une valeur typée, la même
 * forme de doubles simples pour une liste nue), un résultat sans arrondi.
 * f, et ce qu'elle développe, revérifiées à chaque appel (SLDepsOk).
 */

/* les feuilles de la structure t au chemin path du champ arg, en entrées */
static int
SLMaterialize(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, Tcl_Size arg,
	Tcl_DString *path, const TclType *t, SLVal *v, int depth)
{
    Tcl_Size old = Tcl_DStringLength(path);
    int k, n;

    if (depth > 8) {
	return 0;
    }
    if (t->kind == TCLT_DOUBLE) {
	int in = SLInputOf(interp, sig, p, arg, Tcl_DStringValue(path), old);

	if (in < 0) {
	    return 0;
	}
	v->nodes[v->n++] = SLNodeGet(p, MD_VAR, 0, in, -1, 0.0);
	return 1;
    }
    n = SLCount(t);
    for (k = 0; k < n; k++) {
	char buf[32];

	if (old > 0) {
	    Tcl_DStringAppend(path, ".", 1);
	}
	if (t->kind == TCLT_LIST) {
	    snprintf(buf, sizeof(buf), "%d", k);
	    Tcl_DStringAppend(path, buf, -1);
	} else {
	    Tcl_DStringAppend(path, Tcl_GetString(t->fields[k].name), -1);
	}
	if (!SLMaterialize(interp, sig, p, arg, path, SLChild(t, k), v,
		depth + 1)) {
	    Tcl_DStringSetLength(path, old);
	    return 0;
	}
	Tcl_DStringSetLength(path, old);
    }
    return 1;
}

static void
SLValSet(SLVal *v, TclType *t, int typed, int n)
{
    v->t = t;
    v->typed = typed;
    v->n = 0;
    v->nodes = (int *) Tcl_Alloc((n > 0 ? n : 1) * sizeof(int));
}

/* la structure de type t au chemin path du champ arg (path vide : le champ) */
static int
SLValOfArg(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, Tcl_Size arg,
	const char *path, Tcl_Size plen, TclType *t, int typed, SLVal *v)
{
    Tcl_DString ds;
    int ok;

    SLValSet(v, t, typed, SLFlatSize(t, 0));
    Tcl_DStringInit(&ds);
    Tcl_DStringAppend(&ds, path, plen);
    ok = SLMaterialize(interp, sig, p, arg, &ds, t, v, 0);
    Tcl_DStringFree(&ds);
    return ok;
}

/* $nom ou $nom(chemin) : un nom affecté, un nom de motif, un paramètre */
static int
SLValRef(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, const char *n0,
	Tcl_Size nl, const char *ps, Tcl_Size pl, SLVal *v)
{
    Tcl_Size arg;
    int k, off, in;
    TclType *t, *sub;

    for (k = p->nlet - 1; k >= 0; k--) {
	if ((Tcl_Size) strlen(p->letName[k]) == nl
		&& memcmp(p->letName[k], n0, (size_t) nl) == 0) {
	    const SLVal *lv = p->letVal[k];
	    int i;

	    if (ps == NULL) {
		SLValSet(v, lv->t, lv->typed, lv->n);
		for (i = 0; i < lv->n; i++) {
		    v->nodes[v->n++] = lv->nodes[i];
		}
		return 1;
	    }
	    /* $r(0) : seulement d'une structure typée (sinon le corps dit
	     * « variable isn't array ») */
	    if (!lv->typed || lv->t == NULL || lv->t->kind == TCLT_DOUBLE
		    || (sub = SLTypeAt(lv->t, ps, pl, &off)) == NULL) {
		return 0;
	    }
	    k = SLFlatSize(sub, 0);
	    SLValSet(v, sub, 1, k);
	    for (i = 0; i < k; i++) {
		v->nodes[v->n++] = lv->nodes[off + i];
	    }
	    return 1;
	}
    }
    for (k = 0; k < p->nal; k++) {
	if ((Tcl_Size) strlen(p->alName[k]) == nl
		&& memcmp(p->alName[k], n0, (size_t) nl) == 0) {
	    if (ps != NULL) {
		return 0;		/* (pas de $r(0) d'un motif) */
	    }
	    t = p->alT[k];
	    if (t->kind == TCLT_DOUBLE) {
		in = SLInputOf(interp, sig, p, p->alArg[k], p->alPath[k],
			(Tcl_Size) strlen(p->alPath[k]));
		if (in < 0) {
		    return 0;
		}
		SLValSet(v, t, 0, 1);
		v->nodes[v->n++] = SLNodeGet(p, MD_VAR, 0, in, -1, 0.0);
		return 1;
	    }
	    /* une partie d'un motif : une liste nue */
	    return SLValOfArg(interp, sig, p, p->alArg[k], p->alPath[k],
		    (Tcl_Size) strlen(p->alPath[k]), t, 0, v);
	}
    }
    if ((arg = SLArgOf(sig, n0, nl)) < 0) {
	return 0;
    }
    t = TclAnnotTypeOf(interp, sig->a[arg].typeText);
    if (t == NULL) {
	Tcl_ResetResult(interp);
	return 0;
    }
    if (ps == NULL) {
	if (t->kind == TCLT_DOUBLE) {
	    if ((in = SLInputOf(interp, sig, p, arg, NULL, 0)) < 0) {
		return 0;
	    }
	    SLValSet(v, t, 1, 1);
	    v->nodes[v->n++] = SLNodeGet(p, MD_VAR, 0, in, -1, 0.0);
	    return 1;
	}
	return SLFlatSize(t, 0) > 0
		&& SLValOfArg(interp, sig, p, arg, "", 0, t, 1, v);
    }
    if ((sub = SLTypeAt(t, ps, pl, &off)) == NULL) {
	return 0;
    }
    if (sub->kind == TCLT_DOUBLE) {
	if ((in = SLInputOf(interp, sig, p, arg, ps, pl)) < 0) {
	    return 0;
	}
	SLValSet(v, sub, 1, 1);
	v->nodes[v->n++] = SLNodeGet(p, MD_VAR, 0, in, -1, 0.0);
	return 1;
    }
    return SLValOfArg(interp, sig, p, arg, ps, pl, sub, 1, v);
}

/* le champ k de la signature de la procédure développée, par sa position */
static Tcl_Size
SLPosOf(const TclTypedSig *sig, Tcl_Size arg)
{
    Tcl_Size j;

    for (j = 0; j < sig->npos; j++) {
	if (sig->pos[j] == arg) {
	    return j;
	}
    }
    return -1;
}

static void
SLDepAdd(SLProg *p, Tcl_Obj *name, Namespace *ns, Command *cmd)
{
    int k;
    SLDep *d;

    for (k = 0; k < p->ndep; k++) {
	if (p->dep[k].ns == ns && strcmp(Tcl_GetString(p->dep[k].name),
		Tcl_GetString(name)) == 0) {
	    return;
	}
    }
    if (p->ndep == p->capDep) {
	p->capDep = p->capDep ? 2 * p->capDep : 4;
	p->dep = (SLDep *) Tcl_Realloc(p->dep, p->capDep * sizeof(SLDep));
    }
    d = &p->dep[p->ndep++];
    d->name = Tcl_DuplicateObj(name);
    Tcl_IncrRefCount(d->name);
    d->ns = ns;
    ns->refCount++;
    d->cmd = cmd;
    d->epoch = 0;
    if (cmd != NULL) {
	cmd->refCount++;
	d->epoch = cmd->cmdEpoch;
    }
}

/* les procédures développées sont-elles toujours celles que le corps
 * appellerait ? */
static int
SLDepsOk(Tcl_Interp *interp, const SLProg *p)
{
    Interp *iPtr = (Interp *) interp;
    int k;

    for (k = 0; k < p->ndep; k++) {
	const SLDep *d = &p->dep[k];
	Tcl_Command c;

	if (d->cmd != NULL && ((d->cmd->flags & CMD_DYING)
		|| d->cmd->cmdEpoch != d->epoch)) {
	    return 0;
	}
	if (d->ns->flags & (NS_DYING | NS_DEAD)) {
	    return 0;
	}
	if (iPtr->varFramePtr != NULL && iPtr->varFramePtr->nsPtr == d->ns) {
	    c = Tcl_GetCommandFromObj(interp, d->name);
	} else {
	    c = Tcl_FindCommand(interp, Tcl_GetString(d->name),
		    (Tcl_Namespace *) d->ns, 0);
	}
	if ((Command *) c != d->cmd) {
	    return 0;
	}
    }
    return 1;
}

/* v18m : le corps de la procédure compilé (son graphe de forme est alors
 * dans son bytecode), comme à son premier appel */
static void
SLProcCompiled(Tcl_Interp *interp, Proc *procPtr, const char *name)
{
    ByteCode *codePtr;

    ByteCodeGetInternalRep(procPtr->bodyPtr, &tclByteCodeType, codePtr);
    if (codePtr == NULL && procPtr->cmdPtr != NULL) {
	Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	(void) TclProcCompileProc(interp, procPtr, procPtr->bodyPtr,
		procPtr->cmdPtr->nsPtr, "body of proc", name);
	Tcl_RestoreInterpState(interp, st);
    }
}

/* l'appel de nameObj sur les valeurs args : f résolue, ses arguments
 * acceptés par sa liaison, f développée dans p (out : sa valeur) */
static int
SLCallCore(Tcl_Interp *interp, SLProg *p, Tcl_Obj *nameObj, int nargs,
	SLVal *args, SLVal *out)
{
    int k, i, ok = 0, *map = NULL;
    Tcl_Command cmd;
    Proc *cproc;
    TclTypedSig *csig;
    SLProg *cp;

    if (p->cdepth >= 8) {
	return 0;
    }
    cmd = Tcl_FindCommand(interp, Tcl_GetString(nameObj), p->cns, 0);
    SLDepAdd(p, nameObj, (Namespace *) p->cns, (Command *) cmd);
    if (cmd == NULL || TclGetOriginalCommand(cmd) != NULL
	    || (cproc = TclIsProc((Command *) cmd)) == NULL
	    || (csig = (TclTypedSig *) cproc->typedSig) == NULL
	    || csig->n <= 0 || csig->nopts > 0 || csig->vpos >= 0
	    || csig->rest || csig->npos != csig->n || csig->unfold != 0
	    || nargs != csig->npos) {
	return 0;
    }
    for (k = 0; k < csig->n; k++) {
	if (csig->a[k].isVar || csig->a[k].optKind != OPT_NONE) {
	    return 0;
	}
    }
    /* les arguments, acceptés par la liaison de f */
    for (k = 0; k < nargs; k++) {
	TypedArg *a = &csig->a[csig->pos[k]];
	TclType *ct = TclAnnotTypeOf(interp, a->typeText);
	SLVal *v = &args[k];

	if (ct == NULL) {
	    Tcl_ResetResult(interp);
	    return 0;
	}
	if (ct->kind == TCLT_DOUBLE) {
	    /* {double} simple : un flottant calculé ou un double simple */
	    if (ct->nominal || !SLAllPlain(ct, 0) || v->n != 1
		    || (v->t != NULL && (v->t->kind != TCLT_DOUBLE
		    || (v->t != ct && (v->t->nominal
		    || !SLAllPlain(v->t, 0)))))) {
		return 0;
	    }
	} else if (v->t == NULL || v->t->kind == TCLT_DOUBLE
		|| !SLAllPlain(ct, 0) || (v->typed ? v->t != ct
		: !SLSameShape(v->t, ct, 0))) {
	    return 0;
	}
    }
    /* f elle-même, en ligne droite */
    SLProcCompiled(interp, cproc, Tcl_GetString(nameObj));
    cp = SLGet(interp, csig, cproc->bodyPtr,
	    (Tcl_Namespace *) cproc->cmdPtr->nsPtr, p->gen, p->cdepth + 1);
    if (cp == NULL || !cp->ok || cp->retTp == NULL
	    || !SLAllPlain(cp->retTp, 0)
	    || (cp->retTp->kind == TCLT_DOUBLE && cp->retTp->nominal)) {
	return 0;
    }
    map = (int *) Tcl_Alloc((cp->nnode ? cp->nnode : 1) * sizeof(int));
    for (i = 0; i < cp->nnode; i++) {
	const SLNode *nd = &cp->node[i];

	if (nd->op == MD_VAR) {
	    const SLInput *ip = &cp->in[nd->a];
	    Tcl_Size j = SLPosOf(csig, ip->arg);
	    const SLVal *v;

	    if (j < 0) {
		goto done;
	    }
	    v = &args[j];
	    if (ip->path == NULL) {
		if (v->n != 1) {
		    goto done;
		}
		map[i] = v->nodes[0];
	    } else {
		TclType *ct = TclAnnotTypeOf(interp,
			csig->a[ip->arg].typeText);
		int off;

		if (ct == NULL || SLTypeAt(ct, ip->path,
			(Tcl_Size) strlen(ip->path), &off) == NULL
			|| off >= v->n) {
		    Tcl_ResetResult(interp);
		    goto done;
		}
		map[i] = v->nodes[off];
	    }
	} else if (nd->op == MD_CONST) {
	    map[i] = SLNodeGet(p, MD_CONST, 0, -1, -1, nd->k);
	} else {
	    map[i] = SLNodeGet(p, nd->op, nd->fn, map[nd->a],
		    nd->b >= 0 ? map[nd->b] : -1, 0.0);
	}
    }
    SLValSet(out, cp->retTp, 1, cp->nleaf);
    for (i = 0; i < cp->nleaf; i++) {
	out->nodes[out->n++] = map[cp->leaf[i].root];
    }
    for (i = 0; i < cp->ndep; i++) {
	SLDepAdd(p, cp->dep[i].name, cp->dep[i].ns, cp->dep[i].cmd);
    }
    ok = 1;
  done:
    Tcl_Free(map);
    return ok;
}

/* v18m : le nombre de feuilles flottantes d'une structure de forme fixe
 * (1 pour un double), ou -1 */
static int
SLFlatSize(const TclType *t, int depth)
{
    int n = 0, k, c;

    if (t == NULL || depth > 8) {
	return -1;
    }
    switch (t->kind) {
    case TCLT_DOUBLE:
	return 1;
    case TCLT_LIST:
	if (t->arity <= 0 || (c = SLFlatSize(t->elem, depth + 1)) <= 0
		|| t->arity * c > 4096) {
	    return -1;
	}
	return (int) t->arity * c;
    case TCLT_PRODUCT:
	if (t->nfields <= 0) {
	    return -1;
	}
	for (k = 0; k < t->nfields; k++) {
	    if ((c = SLFlatSize(t->fields[k].type, depth + 1)) <= 0
		    || (n += c) > 4096) {
		return -1;
	    }
	}
	return n;
    default:
	return -1;
    }
}

/* des doubles simples partout (ni double(32), ni prédicat, ni lien) : une
 * valeur nue de cette forme y entre sans changer */
static int
SLAllPlain(const TclType *t, int depth)
{
    int k;

    if (t == NULL || depth > 8 || t->binLink != NULL || t->pred != NULL) {
	return 0;
    }
    switch (t->kind) {
    case TCLT_DOUBLE:
	return !t->refine;
    case TCLT_LIST:
	return t->arity > 0 && SLAllPlain(t->elem, depth + 1);
    case TCLT_PRODUCT:
	if (t->nfields <= 0 || t->binTag != NULL) {
	    return 0;
	}
	for (k = 0; k < t->nfields; k++) {
	    if (!SLAllPlain(t->fields[k].type, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    default:
	return 0;
    }
}

static int
SLCount(const TclType *t)
{
    return (int) ((t->kind == TCLT_LIST) ? t->arity : t->nfields);
}

static TclType *
SLChild(const TclType *t, int k)
{
    return (t->kind == TCLT_LIST) ? t->elem : t->fields[k].type;
}

/* même forme : autant de feuilles, imbriquées de même (une liste de n et un
 * produit de n champs se valent : le retour typé les convertit) */
static int
SLSameShape(const TclType *a, const TclType *b, int depth)
{
    int k, n;

    if (a == NULL || b == NULL || depth > 8) {
	return 0;
    }
    if (a->kind == TCLT_DOUBLE || b->kind == TCLT_DOUBLE) {
	return a->kind == b->kind;
    }
    if (!((a->kind == TCLT_LIST && a->arity > 0)
	    || (a->kind == TCLT_PRODUCT && a->nfields > 0))
	    || !((b->kind == TCLT_LIST && b->arity > 0)
	    || (b->kind == TCLT_PRODUCT && b->nfields > 0))
	    || (n = SLCount(a)) != SLCount(b)) {
	return 0;
    }
    for (k = 0; k < n; k++) {
	if (!SLSameShape(SLChild(a, k), SLChild(b, k), depth + 1)) {
	    return 0;
	}
    }
    return 1;
}

/* le type au chemin path (rangs pour les listes, noms pour les produits)
 * dans t, et le rang de sa première feuille ; NULL si le chemin n'y est
 * pas */
static TclType *
SLTypeAt(TclType *t, const char *path, Tcl_Size len, int *offPtr)
{
    const char *q = path, *end = path + len;
    int off = 0;

    while (q < end) {
	const char *z = q;
	int k;

	while (z < end && *z != '.') {
	    z++;
	}
	if (z == q || t == NULL) {
	    return NULL;
	}
	if (t->kind == TCLT_LIST && t->arity > 0) {
	    Tcl_Size i = 0;
	    const char *c;
	    int c1 = SLFlatSize(t->elem, 0);

	    if ((q[0] == '0' && z - q > 1) || c1 <= 0) {
		return NULL;
	    }
	    for (c = q; c < z; c++) {
		if (!isdigit(UCHAR(*c)) || i > 100000) {
		    return NULL;
		}
		i = i * 10 + (*c - '0');
	    }
	    if (i >= t->arity) {
		return NULL;
	    }
	    off += (int) i * c1;
	    t = t->elem;
	} else if (t->kind == TCLT_PRODUCT && t->nfields > 0) {
	    for (k = 0; k < t->nfields; k++) {
		Tcl_Size fl;
		const char *f = Tcl_GetStringFromObj(t->fields[k].name, &fl);

		if (fl == z - q && memcmp(f, q, (size_t) fl) == 0) {
		    break;
		}
		off += SLFlatSize(t->fields[k].type, 0);
	    }
	    if (k == t->nfields) {
		return NULL;
	    }
	    t = t->fields[k].type;
	} else {
	    return NULL;
	}
	q = (z < end) ? z + 1 : z;
    }
    if (SLFlatSize(t, 0) <= 0) {
	return NULL;
    }
    *offPtr = off;
    return t;
}

/* un nom affectable par un renommage : ni un paramètre, ni un nom de motif,
 * ni deux fois dans la même affectation */
static int
SLLetName(TclTypedSig *sig, SLProg *p, const char *ls, const char *le,
	const char **names, const int *lens, int n)
{
    const char *q;
    int k;

    if (!(isalpha(UCHAR(*ls)) || *ls == '_') || n == 64) {
	return 0;
    }
    for (q = ls; q < le; q++) {
	if (!(isalnum(UCHAR(*q)) || *q == '_')) {
	    return 0;
	}
    }
    if (SLArgOf(sig, ls, le - ls) >= 0) {
	return 0;			/* un paramètre : pas un renommage */
    }
    for (k = 0; k < p->nal; k++) {
	if ((Tcl_Size) strlen(p->alName[k]) == le - ls
		&& memcmp(p->alName[k], ls, (size_t) (le - ls)) == 0) {
	    return 0;
	}
    }
    for (k = 0; k < n; k++) {
	if (lens[k] == le - ls && memcmp(names[k], ls,
		(size_t) (le - ls)) == 0) {
	    return 0;			/* (p,p) = … */
	}
    }
    return 1;
}

void
TclTypeSLFreeAny(void *p)
{
    SLFree((SLProg *) p);
}

/*
 * v18m : le graphe de forme d'un corps-expression, fait par l'analyseur
 * d'expr lui-même (Tcl_ParseExpr, la lecture du corps) à la compilation du
 * corps (tclCompile.c : TclTypedProcShapeAux, gardé en AuxData du
 * bytecode), indépendant des types : les instructions (MOTIF = VALEUR),
 * puis le tuple rendu ; des nœuds de calcul (partagés dans une même
 * instruction), des références symboliques ($x, $x(chemin)), des appels
 * ([f ...], leurs mots), des tuples. Ou bien, pourquoi il n'y en a pas
 * (why, et le morceau). La liaison typée (SLCompile) le parcourt à chaque
 * génération des types.
 */

enum {
    SH_INT = 100,		/* une constante entière (k, exacte) */
    SH_REF,			/* $name ou $name(path) */
    SH_CALL,			/* [name mot ...] : kids */
    SH_TUPLE,			/* ( , ) : kids */
    SH_PNAME,			/* un nom de motif */
    SH_POS			/* + unaire */
};

typedef struct SHNode {
    int op;			/* MD_CONST, MD_NEG, MD_ADD... MD_POW, MD_F1,
				 * MD_F2, SH_* */
    int fn;			/* MD_F1, MD_F2 : la fonction */
    int a, b;			/* les opérandes ; SH_CALL, SH_TUPLE : le
				 * premier dans kid[] */
    int n;			/* SH_CALL, SH_TUPLE : leur nombre */
    double k;
    Tcl_Obj *name;		/* SH_REF, SH_CALL, SH_PNAME */
    Tcl_Obj *path;		/* SH_REF : le chemin, ou NULL */
    Tcl_Obj *text;		/* le texte (diagnostics, rapport), ou NULL :
				 * alors la forme canonique de tree, faite au
				 * besoin */
    struct CETree *ct;		/* v18n : le bloc de son sous-arbre (ti),
				 * ou NULL */
    int ti;
} SHNode;

typedef struct SLShape {
    size_t refCount;
    int ok;
    const char *why;
    Tcl_Obj *whyPart;
    int nnode, capNode;
    SHNode *node;
    int nkid, capKid;
    int *kid;
    int nstmt;
    int stmtPat[16], stmtVal[16];
    struct CETree *stmtCT[16];	/* (le bloc de chaque instruction, et son
				 * nœud : sa forme, au besoin) */
    int stmtTi[16];
    int result;
    int scope;			/* (construction : le numéro de
				 * l'instruction courante) */
    Tcl_HashTable keys;		/* (construction : un sous-arbre canonique,
				 * dans son instruction -> son nœud) */
    int keysInit;
} SLShape;

static int SHFromCT(Tcl_Interp *interp, struct SLShape *sh, CETree *ct,
	int i, int depth);
static int SHShorthand(Tcl_Interp *interp, struct SLShape *sh,
	const char *s, Tcl_Size len);

#define SH_WHY_STMT "this statement is neither a tuple assignment " \
	"PATTERN = $param nor a renaming NAME = float expression (or a " \
	"tuple of them)"
#define SH_WHY_PART "this part is not a float computation on cells or " \
	"{double} arguments"

static void
SHRelease(SLShape *sh)
{
    int k;

    if (sh == NULL || --sh->refCount > 0) {
	return;
    }
    for (k = 0; k < sh->nnode; k++) {
	TclTypeDecrIf(sh->node[k].name);
	TclTypeDecrIf(sh->node[k].path);
	TclTypeDecrIf(sh->node[k].text);
	TclTypeCTRelease(sh->node[k].ct);
    }
    for (k = 0; k < sh->nstmt; k++) {
	TclTypeCTRelease(sh->stmtCT[k]);
    }
    TclTypeDecrIf(sh->whyPart);
    if (sh->keysInit) {
	Tcl_DeleteHashTable(&sh->keys);
    }
    if (sh->node != NULL) {
	Tcl_Free(sh->node);
    }
    if (sh->kid != NULL) {
	Tcl_Free(sh->kid);
    }
    Tcl_Free(sh);
}

static int
SHFail(SLShape *sh, const char *why, const char *s, Tcl_Size len)
{
    if (sh->why == NULL) {
	sh->why = why;
	sh->whyPart = Tcl_NewStringObj(s, len);
	Tcl_IncrRefCount(sh->whyPart);
    }
    return -1;
}

/* un nœud (partagé avec un nœud identique de la même instruction) ; kids :
 * les enfants de SH_CALL, SH_TUPLE */
static int
SHNew(SLShape *sh, int op, int fn, int a, int b, double k, Tcl_Obj *name,
	Tcl_Obj *path, const int *kids, int n, const char *s, Tcl_Size len)
{
    int j;
    SHNode *nd;

    /* (name, path : une référence propre, peut-être la seule) */
    if (name != NULL) {
	Tcl_IncrRefCount(name);
    }
    if (path != NULL) {
	Tcl_IncrRefCount(path);
    }
    if (sh->nnode == sh->capNode) {
	sh->capNode = sh->capNode ? 2 * sh->capNode : 32;
	sh->node = (SHNode *) Tcl_Realloc(sh->node,
		sh->capNode * sizeof(SHNode));
    }
    nd = &sh->node[sh->nnode];
    memset(nd, 0, sizeof(*nd));
    nd->op = op;
    nd->fn = fn;
    nd->a = a;
    nd->b = b;
    nd->k = k;
    nd->n = n;
    if (n > 0) {
	if (sh->nkid + n > sh->capKid) {
	    sh->capKid = 2 * (sh->nkid + n) + 16;
	    sh->kid = (int *) Tcl_Realloc(sh->kid, sh->capKid * sizeof(int));
	}
	nd->a = sh->nkid;
	for (j = 0; j < n; j++) {
	    sh->kid[sh->nkid++] = kids[j];
	}
    }
    nd->name = name;
    nd->path = path;
    if (s != NULL) {
	nd->text = Tcl_NewStringObj(s, len);
	Tcl_IncrRefCount(nd->text);
    }
    return sh->nnode++;
}

/* les opérandes (jetons SUB_EXPR) qui suivent l'opérateur op, jusqu'à end */
int
TclTypeSHOperands(Tcl_Token *op, Tcl_Token *end, Tcl_Token **ops, int max)
{
    Tcl_Token *q = op + 1;
    int n = 0;

    while (q < end) {
	if (q->type != TCL_TOKEN_SUB_EXPR || n == max) {
	    return -1;
	}
	ops[n++] = q;
	q += q->numComponents + 1;
    }
    return n;
}

/* [ ( E ) ] : une commande qui n'est que le raccourci ; le texte ( E ), ou
 * NULL */
static const char *
SHShorthandCmd(Tcl_Interp *interp, const char *s, Tcl_Size len,
	Tcl_Size *lenPtr)
{
    Tcl_Parse parse;
    const char *r = NULL, *end;
    Tcl_InterpState st;
    int code;

    if (len < 2 || s[0] != '[' || s[len - 1] != ']') {
	return NULL;
    }
    /* (avec l'interpréteur : un [( … )] d'un mot s'analyse par expr) */
    st = Tcl_SaveInterpState(interp, TCL_OK);
    code = Tcl_ParseCommand(interp, s + 1, len - 2, 1, &parse);
    Tcl_RestoreInterpState(interp, st);
    if (code != TCL_OK) {
	return NULL;
    }
    end = parse.commandStart + parse.commandSize;
    if (parse.numWords == 1 && parse.tokenPtr[0].type == TCL_TOKEN_WORD
	    && parse.tokenPtr[0].numComponents == 1
	    && parse.tokenPtr[1].type == TCL_TOKEN_SUB_EXPR
	    && TclParseAllWhiteSpace(end, (s + len - 1) - end)
		== (s + len - 1) - end) {
	r = parse.tokenPtr[1].start;
	*lenPtr = parse.tokenPtr[1].size;
    }
    Tcl_FreeParse(&parse);
    return r;
}

/* un mot d'un appel (Tcl_ParseCommand) : $x, $x(chemin), [f ...], un
 * nombre */
static int
SHWord(Tcl_Interp *interp, SLShape *sh, Tcl_Token *w)
{
    Tcl_Token *c = w + 1;

    if ((w->type != TCL_TOKEN_WORD && w->type != TCL_TOKEN_SIMPLE_WORD)
	    || w->numComponents < 1) {
	return SHFail(sh, SH_WHY_PART, w->start, w->size);
    }
    if (w->type == TCL_TOKEN_SIMPLE_WORD && c->type == TCL_TOKEN_TEXT) {
	Tcl_Obj *o = Tcl_NewStringObj(c->start, c->size);
	void *ptr;
	int type, r = -1;

	Tcl_IncrRefCount(o);
	if (Tcl_GetNumberFromObj(NULL, o, &ptr, &type) == TCL_OK
		&& type == TCL_NUMBER_DOUBLE && !isnan(*(double *) ptr)
		&& !isinf(*(double *) ptr)) {
	    r = SHNew(sh, MD_CONST, 0, -1, -1, *(double *) ptr, NULL, NULL,
		    NULL, 0, w->start, w->size);
	} else {
	    SHFail(sh, SH_WHY_PART, w->start, w->size);
	}
	Tcl_DecrRefCount(o);
	return r;
    }
    if (w->numComponents == 1 && c->type == TCL_TOKEN_SUB_EXPR
	    && c->size >= 4 && c->start[0] == '[' && c->start[1] == '(') {
	/* [( E )] dans un mot : le texte ( E ) entre les crochets */
	return SHShorthand(interp, sh, c->start + 1, c->size - 2);
    }
    if (w->numComponents == 1 || (c->type == TCL_TOKEN_VARIABLE
	    && (int) c->numComponents + 1 == (int) w->numComponents)) {
	/* un seul morceau : une variable, ou une commande */
	Tcl_Token fake;

	if (c->type == TCL_TOKEN_VARIABLE || c->type == TCL_TOKEN_COMMAND) {
	    /* comme un opérande d'expr : le jeton, dans un SUB_EXPR */
	    Tcl_Token buf[8];
	    int nc = (int) c->numComponents + 1, k;

	    if (nc > 7) {
		return SHFail(sh, SH_WHY_PART, w->start, w->size);
	    }
	    fake.type = TCL_TOKEN_SUB_EXPR;
	    fake.start = w->start;
	    fake.size = w->size;
	    fake.numComponents = nc;
	    buf[0] = fake;
	    for (k = 0; k < nc; k++) {
		buf[k + 1] = c[k];
	    }
	    {
		/* son arbre canonique, puis son nœud */
		Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
		CETree *ct = TclTypeCTOfTokens(interp, buf);
		int r;

		Tcl_RestoreInterpState(interp, st);
		if (ct == NULL) {
		    return SHFail(sh, SH_WHY_PART, w->start, w->size);
		}
		r = SHFromCT(interp, sh, ct, 0, 0);
		TclTypeCTRelease(ct);
		return r;
	    }
	}
    }
    return SHFail(sh, SH_WHY_PART, w->start, w->size);
}

/* [f mot ...] (s le crochet ouvrant, len jusqu'au fermant compris) */
static int
SHCall(Tcl_Interp *interp, SLShape *sh, const char *s, Tcl_Size len)
{
    Tcl_Parse parse;
    Tcl_Token *w;
    int kids[16], n = 0, k, r = -1;
    Tcl_Obj *name;

    if (len < 2 || s[0] != '[' || s[len - 1] != ']') {
	return SHFail(sh, SH_WHY_PART, s, len);
    }
    {
	/* (avec l'interpréteur : un [( … )] d'un mot s'analyse par expr) */
	Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);
	int code = Tcl_ParseCommand(interp, s + 1, len - 2, 1, &parse);

	Tcl_RestoreInterpState(interp, st);
	if (code != TCL_OK) {
	    return SHFail(sh, SH_WHY_PART, s, len);
	}
    }
    /* une seule commande, tout le texte */
    if (parse.numWords < 1 || parse.numWords > 17
	    || TclParseAllWhiteSpace(parse.commandStart + parse.commandSize,
		(s + len - 1) - (parse.commandStart + parse.commandSize))
		!= (s + len - 1) - (parse.commandStart + parse.commandSize)) {
	Tcl_FreeParse(&parse);
	return SHFail(sh, SH_WHY_PART, s, len);
    }
    w = parse.tokenPtr;
    if (w->type != TCL_TOKEN_SIMPLE_WORD || w[1].type != TCL_TOKEN_TEXT) {
	Tcl_FreeParse(&parse);
	return SHFail(sh, SH_WHY_PART, s, len);
    }
    for (k = 0; k < w[1].size; k++) {
	char ch = w[1].start[k];

	if (!(isalnum(UCHAR(ch)) || ch == '_' || ch == ':')) {
	    Tcl_FreeParse(&parse);
	    return SHFail(sh, SH_WHY_PART, s, len);
	}
    }
    name = Tcl_NewStringObj(w[1].start, w[1].size);
    Tcl_IncrRefCount(name);
    w += w->numComponents + 1;
    for (k = 1; k < parse.numWords; k++) {
	if ((kids[n++] = SHWord(interp, sh, w)) < 0) {
	    goto done;
	}
	w += w->numComponents + 1;
    }
    r = SHNew(sh, SH_CALL, 0, -1, -1, 0.0, name, NULL, kids, n, s, len);
  done:
    Tcl_DecrRefCount(name);
    Tcl_FreeParse(&parse);
    return r;
}

/* la forme canonique d'un sous-arbre (diagnostics), ou son texte */
Tcl_Obj *
TclTypeSHTreeText(Tcl_Interp *interp, Tcl_Obj *t, int bare)
{
    Tcl_Obj *out = Tcl_NewObj();
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

    if (TclTypeCEFormat(interp, t, out, bare, 0) != TCL_OK) {
	Tcl_SetObjLength(out, 0);
	Tcl_AppendObjToObj(out, t);
    }
    Tcl_RestoreInterpState(interp, st);
    return out;
}

/* la forme canonique du sous-arbre i d'un bloc (diagnostics : faite au
 * besoin, par la forme en listes) */
static Tcl_Obj *
SHCTText(Tcl_Interp *interp, CETree *ct, int i, int bare)
{
    Tcl_Obj *l = TclTypeCTToList(ct, i), *r;

    Tcl_IncrRefCount(l);
    r = TclTypeSHTreeText(interp, l, bare);
    Tcl_DecrRefCount(l);
    return r;
}

static int
SHFailCT(Tcl_Interp *interp, SLShape *sh, const char *why, CETree *ct, int i)
{
    if (sh->why == NULL) {
	sh->why = why;
	sh->whyPart = SHCTText(interp, ct, i, 0);
	Tcl_IncrRefCount(sh->whyPart);
    }
    return -1;
}

static int SHFromCT(Tcl_Interp *interp, SLShape *sh, CETree *ct, int i,
	int depth);

/* le texte d'un nœud : le sien, ou la forme canonique de son sous-arbre
 * (faite au besoin, gardée) */
static Tcl_Obj *
SHNodeText(Tcl_Interp *interp, SHNode *nd)
{
    if (nd->text == NULL) {
	nd->text = (nd->ct != NULL) ? SHCTText(interp, nd->ct, nd->ti, 0)
		: Tcl_NewObj();
	Tcl_IncrRefCount(nd->text);
    }
    return nd->text;
}

/* le nœud r garde son sous-arbre (sa forme, au besoin) */
static void
SHKeepCT(SLShape *sh, int r, CETree *ct, int i)
{
    if (r >= 0 && sh->node[r].ct == NULL) {
	sh->node[r].ct = ct;
	sh->node[r].ti = i;
	ct->refCount++;
    }
}

/* les éléments d'une chaîne de « , » (arguments, éléments d'un tuple) */
static int
SHFlatChainCT(const CETree *ct, int i, int *out, int max, int *n)
{
    if (ct->node[i].kind == CT_EMPTY) {
	return 1;			/* rien : f() */
    }
    if (ct->node[i].kind == CT_BIN && TclTypeCTIsOp(ct, i, ",")) {
	if (!SHFlatChainCT(ct, CT_L(ct, i), out, max, n) || *n == max) {
	    return 0;
	}
	out[(*n)++] = CT_R(ct, i);
	return 1;
    }
    if (*n == max) {
	return 0;
    }
    out[(*n)++] = i;
    return 1;
}

/* le texte ( E ) : son bloc, puis son nœud */
static int
SHShorthand(Tcl_Interp *interp, SLShape *sh, const char *s, Tcl_Size len)
{
    Tcl_Parse parse;
    CETree *ct = NULL;
    int r;
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

    if (len < 2 || s[0] != '(' || s[len - 1] != ')'
	    || Tcl_ParseExpr(interp, s, len, &parse) != TCL_OK) {
	Tcl_RestoreInterpState(interp, st);
	return SHFail(sh, SH_WHY_PART, s, len);
    }
    if (parse.numTokens > 0) {
	ct = TclTypeCTOfTokens(interp, parse.tokenPtr);
    }
    Tcl_FreeParse(&parse);
    Tcl_RestoreInterpState(interp, st);
    if (ct == NULL) {
	return SHFail(sh, SH_WHY_PART, s, len);
    }
    r = SHFromCT(interp, sh, ct, 0, 0);
    TclTypeCTRelease(ct);
    return r;
}

/*
 * Un sous-arbre canonique (le nœud i du bloc) : son nœud du graphe de
 * forme. Deux sous-arbres de même forme, dans la même instruction, sont le
 * même nœud (une table de hachage, des clés structurelles ; une
 * instruction suivante peut renommer : $s n'y désigne plus la même
 * valeur).
 */
/* (les clés : une chaîne C, sans objet ni snprintf — v18n, coûteux) */
static void
SHKeyInt(Tcl_DString *k, int v)
{
    char b[16], *q = b + sizeof(b);
    unsigned u = (v < 0) ? (unsigned) -v : (unsigned) v;

    *--q = '|';
    do {
	*--q = (char) ('0' + u % 10);
	u /= 10;
    } while (u != 0);
    if (v < 0) {
	*--q = '-';
    }
    Tcl_DStringAppend(k, q, (b + sizeof(b)) - q);
}

/* (une clé déjà vue : son nœud) */
#define SH_FIND_OR(key) \
    do {								\
	Tcl_HashEntry *h2 = Tcl_FindHashEntry(&sh->keys,		\
		Tcl_DStringValue(key));					\
	if (h2 != NULL) {						\
	    Tcl_DStringFree(key);					\
	    return PTR2INT(Tcl_GetHashValue(h2));			\
	}								\
    } while (0)

static int
SHFromCT(Tcl_Interp *interp, SLShape *sh, CETree *ct, int i, int depth)
{
    const CTNode *nd;
    Tcl_DString kbuf, *key = &kbuf;
    Tcl_HashEntry *h;
    const char *tx;
    Tcl_Size tl;
    int isNew, r = -1;

    if (depth > 200) {
	return SHFailCT(interp, sh, SH_WHY_PART, ct, i);
    }
    nd = &ct->node[i];
    Tcl_DStringInit(key);
    SHKeyInt(key, sh->scope);
    if (nd->kind == CT_LEAF) {
	/* une feuille : son texte canonique */
	tx = CT_TEXT(ct, i);
	tl = CT_LEN(ct, i);
	while (tl > 0 && isspace(UCHAR(*tx))) {
	    tx++;
	    tl--;
	}
	while (tl > 0 && isspace(UCHAR(tx[tl - 1]))) {
	    tl--;
	}
	/* (la clé d'une feuille : son texte canonique) */
	Tcl_DStringAppend(key, "L", 1);
	Tcl_DStringAppend(key, tx, tl);
	SH_FIND_OR(key);
	if (tl > 3 && tx[0] == '$' && tx[1] == '{' && tx[tl - 1] == '}') {
	    /* ${x}, ${x(chemin)} */
	    const char *nm = tx + 2, *e = tx + tl - 1, *par;
	    Tcl_Obj *path = NULL;

	    par = (const char *) memchr(nm, '(', (size_t) (e - nm));
	    if (par != NULL) {
		if (e[-1] != ')') {
		    goto bad;
		}
		path = Tcl_NewStringObj(par + 1, (e - 1) - (par + 1));
		e = par;
	    }
	    r = SHNew(sh, SH_REF, 0, -1, -1, 0.0, Tcl_NewStringObj(nm, e - nm),
		    path, NULL, 0, tx, tl);
	} else if (tl > 4 && tx[0] == '"' && tx[1] == '[' && tx[tl - 1] == '"'
		&& tx[tl - 2] == ']') {
	    /* "[f ...]" : un appel ; "[( E )]" : le raccourci */
	    const char *e;
	    Tcl_Size el;

	    if (tx[2] == '(' && tx[tl - 3] == ')') {
		/* [( E )] : comme l'analyseur d'expr, le crochet suivi de la
		 * parenthèse (sans blanc) */
		r = SHShorthand(interp, sh, tx + 2, tl - 4);
	    } else if ((e = SHShorthandCmd(interp, tx + 1, tl - 2, &el))
		    != NULL) {
		r = SHShorthand(interp, sh, e, el);
	    } else {
		r = SHCall(interp, sh, tx + 1, tl - 2);
	    }
	} else if (tl > 0 && tx[0] != '{' && tx[0] != '"') {
	    /* un nombre : double, ou entier exact */
	    char sbuf[64], *buf = sbuf;
	    void *ptr;
	    int type;

	    /* (Tcl_GetNumber lit jusqu'au zéro final : une copie) */
	    if (tl >= (Tcl_Size) sizeof(sbuf)) {
		buf = (char *) Tcl_Alloc((size_t) tl + 1);
	    }
	    {
		memcpy(buf, tx, (size_t) tl);
		buf[tl] = '\0';
		if (Tcl_GetNumber(NULL, buf, tl, &ptr, &type) == TCL_OK) {
		    if (type == TCL_NUMBER_DOUBLE && !isnan(*(double *) ptr)) {
			r = SHNew(sh, MD_CONST, 0, -1, -1, *(double *) ptr,
				NULL, NULL, NULL, 0, tx, tl);
		    } else if (type == TCL_NUMBER_INT
			    && *(Tcl_WideInt *) ptr <= M_EXACT
			    && *(Tcl_WideInt *) ptr >= -M_EXACT) {
			r = SHNew(sh, SH_INT, 0, -1, -1,
				(double) *(Tcl_WideInt *) ptr, NULL, NULL,
				NULL, 0, tx, tl);
		    }
		}
	    }
	    if (buf != sbuf) {
		Tcl_Free(buf);
	    }
	}
	if (r < 0) {
	    goto bad;
	}
	goto done;
    }
    if (nd->kind == CT_PRE || nd->kind == CT_BIN) {
	const char *op = CT_TEXT(ct, i);
	Tcl_Size ol = CT_LEN(ct, i);
	int args[16], na = 0, kids[16], k, a, b;

	if (nd->kind == CT_PRE) {
	    /* unaire, liste, fonction */
	    if (ol == 1 && (op[0] == '-' || op[0] == '+')) {
		if ((a = SHFromCT(interp, sh, ct, CT_X(ct, i), depth + 1)) < 0) {
		    goto fail;
		}
		Tcl_DStringAppend(key, op[0] == '-' ? "U-" : "U+", 2);
		SHKeyInt(key, a);
		SH_FIND_OR(key);
		r = SHNew(sh, op[0] == '-' ? (int) MD_NEG : (int) SH_POS, 0,
			a, -1, 0.0, NULL, NULL, NULL, 0, NULL, 0);
		goto made;
	    }
	    if (!SHFlatChainCT(ct, CT_X(ct, i), args, 16, &na)) {
		goto bad;
	    }
	    if (ol == 2 && op[0] == '(' && op[1] == ')') {
		Tcl_DStringAppend(key, "T", 1);
		for (k = 0; k < na; k++) {
		    if ((kids[k] = SHFromCT(interp, sh, ct, args[k], depth + 1))
			    < 0) {
			goto fail;
		    }
		    SHKeyInt(key, kids[k]);
		}
		SH_FIND_OR(key);
		r = SHNew(sh, SH_TUPLE, 0, -1, -1, 0.0, NULL, NULL, kids, na,
			NULL, 0);
		goto made;
	    } else {
		int f, fn = -1;

		for (f = 0; tclTypeMapFuncs[f].name; f++) {
		    if ((Tcl_Size) strlen(tclTypeMapFuncs[f].name) == ol
			    && memcmp(tclTypeMapFuncs[f].name, op, (size_t) ol) == 0) {
			fn = tclTypeMapFuncs[f].fn;
			break;
		    }
		}
		switch (fn) {
		case MF_SQRT: case MF_SIN: case MF_COS: case MF_TAN:
		case MF_ASIN: case MF_ACOS: case MF_ATAN: case MF_SINH:
		case MF_COSH: case MF_TANH: case MF_EXP: case MF_LOG:
		case MF_LOG10: case MF_FLOOR: case MF_CEIL: case MF_DOUBLE:
		case MF_ABS:
		    if (na != 1) {
			goto bad;
		    }
		    if ((a = SHFromCT(interp, sh, ct, args[0], depth + 1)) < 0) {
			goto fail;
		    }
		    b = -1;
		    break;
		case MF_POWF: case MF_ATAN2: case MF_FMOD: case MF_HYPOT:
		    if (na != 2) {
			goto bad;
		    }
		    if ((a = SHFromCT(interp, sh, ct, args[0], depth + 1)) < 0
			    || (b = SHFromCT(interp, sh, ct, args[1], depth + 1))
			    < 0) {
			goto fail;
		    }
		    break;
		default:
		    goto bad;
		}
		Tcl_DStringAppend(key, "F", 1);
		SHKeyInt(key, fn);
		SHKeyInt(key, a);
		SHKeyInt(key, b);
		SH_FIND_OR(key);
		r = SHNew(sh, b < 0 ? MD_F1 : MD_F2, fn, a, b, 0.0, NULL,
			NULL, NULL, 0, NULL, 0);
		goto made;
	    }
	}
	if ((ol == 1 && strchr("+-*/", op[0]) != NULL)
		|| (ol == 2 && op[0] == '*' && op[1] == '*')) {
	    int mop = (ol == 2) ? MD_POW : op[0] == '+' ? MD_ADD
		    : op[0] == '-' ? MD_SUB : op[0] == '*' ? MD_MUL : MD_DIV;

	    if ((a = SHFromCT(interp, sh, ct, CT_L(ct, i), depth + 1)) < 0
		    || (b = SHFromCT(interp, sh, ct, CT_R(ct, i), depth + 1))
		    < 0) {
		goto fail;
	    }
	    Tcl_DStringAppend(key, "B", 1);
	    SHKeyInt(key, mop);
	    SHKeyInt(key, a);
	    SHKeyInt(key, b);
	    SH_FIND_OR(key);
	    r = SHNew(sh, mop, 0, a, b, 0.0, NULL, NULL, NULL, 0, NULL, 0);
	    goto made;
	}
    }
  bad:
    Tcl_DStringFree(key);
    return SHFailCT(interp, sh, SH_WHY_PART, ct, i);
  fail:
    Tcl_DStringFree(key);
    return -1;
  made:
    SHKeepCT(sh, r, ct, i);
  done:
    if (r >= 0) {
	h = Tcl_CreateHashEntry(&sh->keys, Tcl_DStringValue(key), &isNew);
	Tcl_SetHashValue(h, INT2PTR(r));
    }
    Tcl_DStringFree(key);
    return r;
}

/* un motif du bloc : un nom nu, ou un tuple de motifs */
static int
SHPatternCT(Tcl_Interp *interp, SLShape *sh, CETree *ct, int i, int depth)
{
    const char *tx;
    Tcl_Size tl, k;
    int na = 0, args[64], kids[64], j;

    (void) interp;
    if (depth > 8) {
	return -1;
    }
    if (ct->node[i].kind == CT_LEAF) {
	tx = CT_TEXT(ct, i);
	tl = CT_LEN(ct, i);
	if (tl == 0 || isdigit(UCHAR(tx[0]))) {
	    return -1;
	}
	for (k = 0; k < tl; k++) {
	    if (!(isalnum(UCHAR(tx[k])) || tx[k] == '_')) {
		return -1;
	    }
	}
	return SHNew(sh, SH_PNAME, 0, -1, -1, 0.0, Tcl_NewStringObj(tx, tl),
		NULL, NULL, 0, tx, tl);
    }
    if (ct->node[i].kind == CT_PRE && TclTypeCTIsOp(ct, i, "()")
	    && SHFlatChainCT(ct, CT_X(ct, i), args, 64, &na) && na >= 2) {
	int r;

	for (j = 0; j < na; j++) {
	    if ((kids[j] = SHPatternCT(interp, sh, ct, args[j], depth + 1))
		    < 0) {
		return -1;
	    }
	}
	r = SHNew(sh, SH_TUPLE, 0, -1, -1, 0.0, NULL, NULL, kids, na,
		NULL, 0);
	SHKeepCT(sh, r, ct, i);
	return r;
    }
    return -1;
}

/* les instructions d'une chaîne de « ; » (de gauche à droite) */
static int
SHFlatSemiCT(const CETree *ct, int i, int *out, int max, int *n)
{
    if (ct->node[i].kind == CT_BIN && TclTypeCTIsOp(ct, i, ";")) {
	if (!SHFlatSemiCT(ct, CT_L(ct, i), out, max, n) || *n == max) {
	    return 0;
	}
	out[(*n)++] = CT_R(ct, i);
	return 1;
    }
    if (*n == max) {
	return 0;
    }
    out[(*n)++] = i;
    return 1;
}

/* le graphe de forme d'un corps ( … ), depuis son bloc */
static SLShape *
SHBuild(Tcl_Interp *interp, const char *script, Tcl_Size len)
{
    SLShape *sh = (SLShape *) Tcl_Alloc(sizeof(SLShape));
    Tcl_Parse parse;
    CETree *ct = NULL;
    int parts[17], np = 0, k;
    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

    memset(sh, 0, sizeof(SLShape));
    sh->refCount = 1;
    sh->result = -1;
    Tcl_InitHashTable(&sh->keys, TCL_STRING_KEYS);
    sh->keysInit = 1;
    if (Tcl_ParseExpr(interp, script, len, &parse) != TCL_OK) {
	Tcl_RestoreInterpState(interp, st);
	sh->why = "the body is not one parenthesized expression";
	return sh;
    }
    if (parse.numTokens > 0) {
	ct = TclTypeCTOfTokens(interp, parse.tokenPtr);
    }
    if (ct == NULL) {
	/* hors de la forme canonique : le morceau, dans le message */
	sh->why = SH_WHY_PART;
	sh->whyPart = Tcl_GetObjResult(interp);
	Tcl_IncrRefCount(sh->whyPart);
	Tcl_FreeParse(&parse);
	Tcl_RestoreInterpState(interp, st);
	return sh;
    }
    Tcl_FreeParse(&parse);
    Tcl_RestoreInterpState(interp, st);
    if (!SHFlatSemiCT(ct, 0, parts, 17, &np)) {
	sh->why = "too many statements";
	goto done;
    }
    for (k = 0; k < np - 1; k++) {
	int pat, val, s = parts[k];

	sh->scope = k;
	if (!(ct->node[s].kind == CT_BIN && TclTypeCTIsOp(ct, s, "="))
		|| (pat = SHPatternCT(interp, sh, ct, CT_L(ct, s), 0)) < 0) {
	    SHFailCT(interp, sh, SH_WHY_STMT, ct, s);
	    goto done;
	}
	if ((val = SHFromCT(interp, sh, ct, CT_R(ct, s), 0)) < 0) {
	    if (sh->why == NULL) {
		SHFailCT(interp, sh, SH_WHY_STMT, ct, s);
	    }
	    goto done;
	}
	sh->stmtPat[sh->nstmt] = pat;
	sh->stmtVal[sh->nstmt] = val;
	sh->stmtCT[sh->nstmt] = ct;	/* (l'arbre : sa forme, au besoin) */
	sh->stmtTi[sh->nstmt] = s;
	ct->refCount++;
	sh->nstmt++;
    }
    sh->scope = np - 1;
    if ((sh->result = SHFromCT(interp, sh, ct, parts[np - 1], 0)) >= 0) {
	sh->ok = 1;
    }
  done:
    TclTypeCTRelease(ct);
    return sh;
}

static void *
SHAuxDup(void *cd)
{
    ((SLShape *) cd)->refCount++;
    return cd;
}

static void
SHAuxFree(void *cd)
{
    SHRelease((SLShape *) cd);
}

static const AuxDataType slShapeAuxType = {
    "typedStraightShape", SHAuxDup, SHAuxFree, NULL, NULL
};

/* (tclCompile.c) : l'expression script..numBytes est-elle tout le corps
 * d'une procédure typée ? Son graphe de forme, en AuxData */
void
TclTypedProcShapeAux(Tcl_Interp *interp, const char *script,
	Tcl_Size numBytes, CompileEnv *envPtr)
{
    const char *s = envPtr->source, *e = s + envPtr->numSrcBytes;

    while (s < e && isspace(UCHAR(*s))) {
	s++;
    }
    while (e > s && isspace(UCHAR(e[-1]))) {
	e--;
    }
    if (s != script || e != script + numBytes) {
	return;				/* une partie du corps */
    }
    (void) TclCreateAuxData(SHBuild(interp, script, numBytes),
	    &slShapeAuxType, envPtr);
}

/* le graphe de forme du corps : celui que la compilation du corps a gardé
 * dans son bytecode (une référence). Sans lui, le corps n'a pas été
 * compilé comme une expression (des blancs après la parenthèse fermante,
 * par exemple : le corps échouerait) : pas de ligne droite. */
static SLShape *
SHOf(TCL_UNUSED(Tcl_Interp *), Tcl_Obj *bodyPtr)
{
    ByteCode *codePtr;
    Tcl_Size k;
    SLShape *sh;

    ByteCodeGetInternalRep(bodyPtr, &tclByteCodeType, codePtr);
    if (codePtr != NULL) {
	for (k = 0; k < codePtr->numAuxDataItems; k++) {
	    if (codePtr->auxDataArrayPtr[k].type == &slShapeAuxType) {
		sh = (SLShape *) codePtr->auxDataArrayPtr[k].clientData;
		sh->refCount++;
		return sh;
	    }
	}
    }
    sh = (SLShape *) Tcl_Alloc(sizeof(SLShape));
    memset(sh, 0, sizeof(SLShape));
    sh->refCount = 1;
    sh->why = "the body is not one parenthesized expression";
    return sh;
}

/* --- la liaison typée du graphe de forme ------------------------------- */

static int SHMatch(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p,
	SLShape *sh, int x, TclType *t, int depth);

/* un flottant : son nœud, *typ 1 (flottant) ou 0 (constante entière),
 * comme TclTypeMDType ; -1 hors du sous-ensemble */
static int
SHScalar(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int x, int *typ, int depth)
{
    SHNode *nd = &sh->node[x];
    int a, b, ta, tb;

    *typ = 1;
    if (depth > 64) {
	return -1;
    }
    switch (nd->op) {
    case MD_CONST:
	return SLNodeGet(p, MD_CONST, 0, -1, -1, nd->k);
    case SH_INT:
	*typ = 0;
	return SLNodeGet(p, MD_CONST, 0, -1, -1, nd->k);
    case SH_REF: {
	Tcl_Size nl, pl = 0, arg;
	const char *nm = Tcl_GetStringFromObj(nd->name, &nl);
	const char *ps = nd->path ? Tcl_GetStringFromObj(nd->path, &pl)
		: NULL;
	int k, in;
	SLVal v;

	for (k = p->nlet - 1; k >= 0; k--) {
	    if ((Tcl_Size) strlen(p->letName[k]) == nl
		    && memcmp(p->letName[k], nm, (size_t) nl) == 0) {
		break;
	    }
	}
	if (k >= 0) {
	    int r = -1;

	    memset(&v, 0, sizeof(v));
	    if (SLValRef(interp, sig, p, nm, nl, ps, pl, &v) && v.n == 1
		    && (v.t == NULL || v.t->kind == TCLT_DOUBLE)) {
		r = v.nodes[0];
	    }
	    if (v.nodes != NULL) {
		Tcl_Free(v.nodes);
	    }
	    return r;
	}
	for (k = 0; k < p->nal; k++) {
	    if ((Tcl_Size) strlen(p->alName[k]) == nl
		    && memcmp(p->alName[k], nm, (size_t) nl) == 0) {
		break;
	    }
	}
	if (k < p->nal) {
	    /* (le corps ne lit pas $r(0) d'un motif) */
	    if (ps != NULL || p->alT[k]->kind != TCLT_DOUBLE) {
		return -1;
	    }
	    in = SLInputOf(interp, sig, p, p->alArg[k], p->alPath[k],
		    (Tcl_Size) strlen(p->alPath[k]));
	} else {
	    if ((arg = SLArgOf(sig, nm, nl)) < 0) {
		return -1;
	    }
	    in = SLInputOf(interp, sig, p, arg, ps, pl);
	}
	return (in < 0) ? -1 : SLNodeGet(p, MD_VAR, 0, in, -1, 0.0);
    }
    case SH_CALL: {
	SLVal v;
	int r = -1;

	memset(&v, 0, sizeof(v));
	if (SHWhole(interp, sig, p, sh, x, &v) && v.n == 1
		&& (v.t == NULL || v.t->kind == TCLT_DOUBLE)) {
	    r = v.nodes[0];
	}
	if (v.nodes != NULL) {
	    Tcl_Free(v.nodes);
	}
	return r;
    }
    case SH_POS:
    case MD_NEG:
	a = SHScalar(interp, sig, p, sh, nd->a, &ta, depth + 1);
	if (a < 0 || ta != 1) {
	    return -1;
	}
	return (nd->op == SH_POS) ? a : SLNodeGet(p, MD_NEG, 0, a, -1, 0.0);
    case MD_ADD: case MD_SUB: case MD_MUL: case MD_DIV: case MD_POW:
	a = SHScalar(interp, sig, p, sh, nd->a, &ta, depth + 1);
	b = (a < 0) ? -1 : SHScalar(interp, sig, p, sh, nd->b, &tb,
		depth + 1);
	if (b < 0 || (ta == 0 && tb == 0)) {
	    return -1;
	}
	return SLNodeGet(p, nd->op, 0, a, b, 0.0);
    case MD_F1:
	a = SHScalar(interp, sig, p, sh, nd->a, &ta, depth + 1);
	if (a < 0 || ta != 1) {
	    return -1;
	}
	return SLNodeGet(p, MD_F1, nd->fn, a, -1, 0.0);
    case MD_F2:
	a = SHScalar(interp, sig, p, sh, nd->a, &ta, depth + 1);
	b = (a < 0) ? -1 : SHScalar(interp, sig, p, sh, nd->b, &tb,
		depth + 1);
	if (b < 0 || ta != 1 || tb != 1) {
	    return -1;
	}
	return SLNodeGet(p, MD_F2, nd->fn, a, b, 0.0);
    default:
	return -1;
    }
}

/* une valeur entière : $x, $x(chemin), [f ...], un flottant écrit */
static int
SHWhole(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int x, SLVal *v)
{
    SHNode *nd = &sh->node[x];

    switch (nd->op) {
    case SH_REF: {
	Tcl_Size nl, pl = 0;
	const char *nm = Tcl_GetStringFromObj(nd->name, &nl);
	const char *ps = nd->path ? Tcl_GetStringFromObj(nd->path, &pl)
		: NULL;

	return SLValRef(interp, sig, p, nm, nl, ps, pl, v);
    }
    case MD_CONST:
	SLValSet(v, NULL, 0, 1);
	v->nodes[v->n++] = SLNodeGet(p, MD_CONST, 0, -1, -1, nd->k);
	return 1;
    case SH_CALL: {
	SLVal args[16];
	int k, ok = 0;

	if (nd->n > 16) {
	    return 0;
	}
	memset(args, 0, sizeof(args));
	for (k = 0; k < nd->n; k++) {
	    if (!SHWhole(interp, sig, p, sh, sh->kid[nd->a + k], &args[k])) {
		goto done;
	    }
	}
	ok = SLCallCore(interp, p, nd->name, nd->n, args, v);
      done:
	for (k = 0; k < 16; k++) {
	    if (args[k].nodes != NULL) {
		Tcl_Free(args[k].nodes);
	    }
	}
	return ok;
    }
    default: {
	/* v18m : un calcul flottant (un argument [( E )]) : sa valeur */
	int typ, r = SHScalar(interp, sig, p, sh, x, &typ, 0);

	if (r < 0 || typ != 1) {
	    return 0;
	}
	SLValSet(v, NULL, 0, 1);
	v->nodes[v->n++] = r;
	return 1;
    }
    }
}

/* le motif pat (un nom de motif ou un tuple de motifs) reçoit v */
static int
SHLetBind(TclTypedSig *sig, SLProg *p, SLShape *sh, int pat, const SLVal *v,
	int typed, const char **names, int *lens, SLVal **vals, int *n,
	int depth)
{
    SHNode *nd = &sh->node[pat];

    if (depth > 8) {
	return 0;
    }
    if (nd->op == SH_TUPLE) {
	int m = nd->n, k, off = 0;

	if (v->t == NULL || v->t->kind == TCLT_DOUBLE || SLCount(v->t) != m) {
	    return 0;
	}
	for (k = 0; k < m; k++) {
	    TclType *ct = SLChild(v->t, k);
	    int c = SLFlatSize(ct, 0);
	    SLVal sub;

	    sub.t = ct;
	    sub.typed = 0;
	    sub.n = c;
	    sub.nodes = v->nodes + off;
	    if (c <= 0 || off + c > v->n || !SHLetBind(sig, p, sh,
		    sh->kid[nd->a + k], &sub, 0, names, lens, vals, n,
		    depth + 1)) {
		return 0;
	    }
	    off += c;
	}
	return 1;
    } else {
	Tcl_Size len;
	const char *ls = Tcl_GetStringFromObj(nd->name, &len);
	SLVal *c;
	int i;

	if (nd->op != SH_PNAME
		|| !SLLetName(sig, p, ls, ls + len, names, lens, *n)) {
	    return 0;
	}
	c = (SLVal *) Tcl_Alloc(sizeof(SLVal));
	c->t = v->t;
	c->typed = typed;
	c->n = v->n;
	c->nodes = (int *) Tcl_Alloc((v->n > 0 ? v->n : 1) * sizeof(int));
	for (i = 0; i < v->n; i++) {
	    c->nodes[i] = v->nodes[i];
	}
	names[*n] = ls;
	lens[*n] = (int) len;
	vals[(*n)++] = c;
	return 1;
    }
}

/*
 * v18m : une affectation de confort, MOTIF = VALEUR : un nom = une
 * expression flottante, un tuple de noms = un tuple de valeurs de la même
 * forme ((p,q) = ($a*$d, $b*$c)), ou un motif = une structure entière ($r,
 * $P(chemin), [f ...] développé : (A,B,C) = [cross $u $v]). Ce n'est qu'un
 * renommage : chaque nom désigne des nœuds, sans variable à l'exécution.
 * Les valeurs sont toutes prises avant que les noms le soient ((a,b) =
 * ($b,$a) échange). Un nom peut être réaffecté (il désigne alors la
 * nouvelle valeur) ; pas un paramètre ni un nom d'une affectation MOTIF =
 * $param. 0 si ce n'en est pas une.
 */
static int
SHLetCollect(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int pat, int val, const char **names, int *lens, SLVal **vals,
	int *n, int depth)
{
    SHNode *pn = &sh->node[pat], *vn = &sh->node[val];
    SLVal v;
    int ok, typ;

    if (depth > 8) {
	return 0;
    }
    if (pn->op == SH_TUPLE && vn->op == SH_TUPLE && pn->n == vn->n) {
	int k;

	for (k = 0; k < pn->n; k++) {
	    if (!SHLetCollect(interp, sig, p, sh, sh->kid[pn->a + k],
		    sh->kid[vn->a + k], names, lens, vals, n, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    }
    memset(&v, 0, sizeof(v));
    if (vn->op == SH_REF || vn->op == SH_CALL) {
	/* une valeur entière : nom, $P(chemin), appel développé */
	if (SHWhole(interp, sig, p, sh, val, &v)) {
	    ok = SHLetBind(sig, p, sh, pat, &v, v.typed, names, lens, vals,
		    n, depth);
	    Tcl_Free(v.nodes);
	    return ok;
	}
	if (v.nodes != NULL) {
	    Tcl_Free(v.nodes);
	    memset(&v, 0, sizeof(v));
	}
    }
    if (pn->op != SH_PNAME) {
	return 0;
    }
    /* un nom = une expression flottante */
    SLValSet(&v, NULL, 0, 1);
    v.nodes[0] = SHScalar(interp, sig, p, sh, val, &typ, 0);
    if (v.nodes[0] < 0 || typ != 1) {
	Tcl_Free(v.nodes);
	return 0;
    }
    v.n = 1;
    ok = SHLetBind(sig, p, sh, pat, &v, 0, names, lens, vals, n, depth);
    Tcl_Free(v.nodes);
    return ok;
}

static int
SHLet(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int pat, int val)
{
    const char *names[64];
    int lens[64], n = 0, k, j, ok;
    SLVal *vals[64];

    ok = SHLetCollect(interp, sig, p, sh, pat, val, names, lens, vals, &n,
	    0);
    for (k = 0; k < n; k++) {
	if (!ok) {
	    SLValFree(vals[k]);
	    continue;
	}
	for (j = 0; j < p->nlet; j++) {
	    if ((int) strlen(p->letName[j]) == lens[k]
		    && memcmp(p->letName[j], names[k], (size_t) lens[k]) == 0) {
		break;
	    }
	}
	if (j == p->nlet) {
	    if (p->nlet == 64) {
		SLValFree(vals[k]);
		ok = 0;
		continue;
	    }
	    p->letName[j] = (char *) Tcl_Alloc((size_t) lens[k] + 1);
	    memcpy(p->letName[j], names[k], (size_t) lens[k]);
	    p->letName[j][lens[k]] = '\0';
	    p->letVal[j] = NULL;
	    p->nlet++;
	}
	SLValFree(p->letVal[j]);
	p->letVal[j] = vals[k];
    }
    return ok;
}

/* MOTIF = $param : chaque nom du motif désigne sa case (ou sa
 * sous-structure, (r0, r1, r2) = $m) du paramètre, sans la lire */
static int
SHPatternAlias(TclTypedSig *sig, SLProg *p, SLShape *sh, int pat, TclType *t,
	Tcl_Size arg, Tcl_DString *path, int depth)
{
    SHNode *nd = &sh->node[pat];
    int k;

    if (depth > 8) {
	return 0;
    }
    if (nd->op == SH_PNAME) {
	Tcl_Size len;
	const char *s = Tcl_GetStringFromObj(nd->name, &len);

	if (p->nal == 64 || Tcl_DStringLength(path) == 0
		|| (t->kind != TCLT_DOUBLE && SLFlatSize(t, 0) <= 0)
		|| SLArgOf(sig, s, len) >= 0) {
	    return 0;
	}
	for (k = 0; k < p->nal; k++) {
	    if ((Tcl_Size) strlen(p->alName[k]) == len
		    && memcmp(p->alName[k], s, (size_t) len) == 0) {
		return 0;
	    }
	}
	p->alName[p->nal] = (char *) Tcl_Alloc((size_t) len + 1);
	memcpy(p->alName[p->nal], s, (size_t) len);
	p->alName[p->nal][len] = '\0';
	p->alPath[p->nal] = (char *) Tcl_Alloc((size_t)
		Tcl_DStringLength(path) + 1);
	strcpy(p->alPath[p->nal], Tcl_DStringValue(path));
	p->alT[p->nal] = t;
	p->alArg[p->nal++] = arg;
	return 1;
    }
    if (nd->op != SH_TUPLE || t->kind == TCLT_DOUBLE
	    || !((t->kind == TCLT_LIST && t->arity > 0)
	    || (t->kind == TCLT_PRODUCT && t->nfields > 0))
	    || nd->n != SLCount(t)) {
	return 0;
    }
    for (k = 0; k < nd->n; k++) {
	Tcl_Size old = Tcl_DStringLength(path);
	TclType *ct = SLChild(t, k);
	char buf[32];
	int ok;

	if (ct == NULL) {
	    return 0;
	}
	if (old > 0) {
	    Tcl_DStringAppend(path, ".", 1);
	}
	if (t->kind == TCLT_LIST) {
	    snprintf(buf, sizeof(buf), "%d", k);
	    Tcl_DStringAppend(path, buf, -1);
	} else {
	    Tcl_DStringAppend(path, Tcl_GetString(t->fields[k].name), -1);
	}
	ok = SHPatternAlias(sig, p, sh, sh->kid[nd->a + k], ct, arg, path,
		depth + 1);
	Tcl_DStringSetLength(path, old);
	if (!ok) {
	    return 0;
	}
    }
    return 1;
}

static int
SHAssign(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int pat, int val)
{
    SHNode *vn = &sh->node[val];
    Tcl_Size arg, nl;
    const char *nm;
    TclType *tp;
    Tcl_DString path;
    int ok;

    if (vn->op != SH_REF || vn->path != NULL) {
	return 0;
    }
    nm = Tcl_GetStringFromObj(vn->name, &nl);
    if ((arg = SLArgOf(sig, nm, nl)) < 0) {
	return 0;
    }
    tp = TclAnnotTypeOf(interp, sig->a[arg].typeText);
    if (tp == NULL) {
	Tcl_ResetResult(interp);
	return 0;
    }
    Tcl_DStringInit(&path);
    ok = SHPatternAlias(sig, p, sh, pat, tp, arg, &path, 0);
    Tcl_DStringFree(&path);
    return ok;
}

/* la partie x du tuple rendu, de type t : un tuple de la forme de t, une
 * structure entière de même forme, ou une feuille (un flottant) */
static int
SHMatch(Tcl_Interp *interp, TclTypedSig *sig, SLProg *p, SLShape *sh,
	int x, TclType *t, int depth)
{
    SHNode *nd = &sh->node[x];
    Tcl_Size n, k;

    if (depth > 8) {
	return 0;
    }
    if (t->kind == TCLT_DOUBLE) {
	int typ, r = SHScalar(interp, sig, p, sh, x, &typ, 0);

	if (r < 0 || typ != 1) {
	    if (p->whyLeaf == NULL) {
		p->whyLeaf = SHNodeText(interp, nd);
		Tcl_IncrRefCount(p->whyLeaf);
	    }
	    return 0;
	}
	SLShapePush(p, p->nleaf);
	return SLLeafAddNode(p, r);
    }
    if (t->kind == TCLT_LIST && t->arity > 0) {
	n = t->arity;
    } else if (t->kind == TCLT_PRODUCT && t->nfields > 0) {
	n = t->nfields;
    } else {
	return 0;
    }
    if (nd->op == SH_REF || nd->op == SH_CALL) {
	/* une structure entière à cette place : un nom, $P(chemin), un
	 * appel développé, de la même forme (le retour typé convertit une
	 * liste en produit de même forme, et inversement) */
	SLVal v;
	int i = 0, ok;

	memset(&v, 0, sizeof(v));
	ok = SHWhole(interp, sig, p, sh, x, &v) && v.t != NULL
		&& v.t->kind != TCLT_DOUBLE && SLSameShape(v.t, t, 0)
		&& SLPushVal(p, t, &v, &i);
	if (v.nodes != NULL) {
	    Tcl_Free(v.nodes);
	}
	if (!ok && p->whyLeaf == NULL) {
	    p->whyLeaf = SHNodeText(interp, nd);
	    Tcl_IncrRefCount(p->whyLeaf);
	}
	return ok;
    }
    if (nd->op != SH_TUPLE) {
	return 0;
    }
    if (nd->n == 1 && n != 1) {
	return SHMatch(interp, sig, p, sh, sh->kid[nd->a], t, depth + 1);
    }
    if (nd->n != n) {
	return 0;
    }
    SLShapePush(p, (int) -n);
    for (k = 0; k < n; k++) {
	TclType *ct = SLChild(t, (int) k);

	if (ct == NULL || !SHMatch(interp, sig, p, sh,
		sh->kid[nd->a + k], ct, depth + 1)) {
	    return 0;
	}
    }
    return 1;
}

/* v18n : given, un graphe de forme déjà fait (le corps d'un lmap), sinon
 * celui du bytecode du corps */
static SLProg *
SLCompileEx(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Obj *bodyPtr,
	size_t gen, Tcl_Namespace *ns, int depth, SLShape *given)
{
    SLProg *p = (SLProg *) Tcl_Alloc(sizeof(SLProg));
    Tcl_Size len, per = 0;
    const char *s, *e;
    TclType *rt;

    memset(p, 0, sizeof(SLProg));
    p->body = bodyPtr;
    Tcl_IncrRefCount(bodyPtr);
    p->gen = gen;
    p->cns = ns;
    p->cdepth = depth;
    s = Tcl_GetStringFromObj(bodyPtr, &len);
    e = s + len;
    SLTrim(&s, &e);
    rt = (sig->retText != NULL && sig->unfold == 0 && !sig->rest
	    && sig->nopts == 0) ? TclAnnotTypeOf(interp, sig->retText) : NULL;
    if (rt == NULL) {
	Tcl_ResetResult(interp);
	p->why = "no plain typed return (or options, args, {*}T)";
	return p;
    }
    /* v18m : en cases (une liste de longueur fixe en cases de
     * flottants), sinon toute collection typée de forme fixe (listes de
     * longueur fixe, produits) faite de flottants : le résultat en listes,
     * puis le retour typé ordinaire */
    p->cells = (rt->kind == TCLT_LIST && rt->arity > 0 && rt->elem != NULL
	    && (rt->compactWanted || rt->elem->compactWanted)
	    && (per = TclCompactFloatLeaves(rt->elem)) > 0);
    if (!p->cells && !((rt->kind == TCLT_LIST && rt->arity > 0)
	    || (rt->kind == TCLT_PRODUCT && rt->nfields > 0)
	    || (rt->kind == TCLT_DOUBLE && !rt->nominal
		&& SLAllPlain(rt, 0)))) {
	/* (v18m : un double simple aussi, {double}dot) */
	p->why = "the return type is neither a plain double nor a "
		"fixed-shape collection of floats";
	return p;
    }
    if (s == e || *s != '(') {
	p->why = "the body is not one parenthesized expression";
	return p;
    }
    {
	/* v18m : le graphe de forme de l'analyseur d'expr, lié aux types */
	SLShape *sh;
	int k;

	if (given != NULL) {
	    sh = given;
	    sh->refCount++;
	} else {
	    sh = SHOf(interp, bodyPtr);
	}

	if (!sh->ok) {
	    p->why = sh->why;
	    if (sh->whyPart != NULL) {
		p->whyLeaf = sh->whyPart;
		Tcl_IncrRefCount(p->whyLeaf);
	    }
	    SHRelease(sh);
	    return p;
	}
	for (k = 0; k < sh->nstmt; k++) {
	    if (!SHAssign(interp, sig, p, sh, sh->stmtPat[k], sh->stmtVal[k])
		    && !SHLet(interp, sig, p, sh, sh->stmtPat[k],
			sh->stmtVal[k])) {
		p->why = SH_WHY_STMT;
		TclTypeDecrIf(p->whyLeaf);
		p->whyLeaf = SHCTText(interp, sh->stmtCT[k], sh->stmtTi[k],
			0);
		Tcl_IncrRefCount(p->whyLeaf);
		SHRelease(sh);
		return p;
	    }
	}
	if (!SHMatch(interp, sig, p, sh, sh->result, rt, 0)
		|| (p->cells && p->nleaf != rt->arity * per)) {
	    p->why = (p->whyLeaf != NULL) ? SH_WHY_PART
		    : "the tuples do not have the shape of the return type";
	    SHRelease(sh);
	    return p;
	}
	SHRelease(sh);
	p->retTp = rt;
	p->nelem = (rt->kind == TCLT_LIST) ? rt->arity : 1;
	p->ok = 1;
	return p;
    }
}

static SLProg *
SLCompile(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Obj *bodyPtr,
	size_t gen, Tcl_Namespace *ns, int depth)
{
    return SLCompileEx(interp, sig, bodyPtr, gen, ns, depth, NULL);
}

/*
 * v18m : straight -graph PROC : le graphe exécuté, lisible par un script :
 * inputs (les entrées : champ, ou champ(chemin)), nodes (dans l'ordre de
 * calcul : {in K}, {const X}, {neg A}, {+ A B} - * / **, {sqrt A},
 * {hypot A B}...), leaves (les nœuds du tuple rendu, dans l'ordre), inlined
 * (les procédures développées).
 */
static Tcl_Obj *
SLGraphObj(TclTypedSig *sig, const SLProg *p)
{
    Tcl_Obj *r = Tcl_NewListObj(0, NULL), *l;
    int k, f;

    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < p->nin; k++) {
	const SLInput *ip = &p->in[k];
	Tcl_Obj *nm = Tcl_DuplicateObj(sig->a[ip->arg].local);

	if (ip->path != NULL) {
	    Tcl_AppendPrintfToObj(nm, "(%s)", ip->path);
	}
	Tcl_ListObjAppendElement(NULL, l, nm);
    }
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("inputs", -1));
    Tcl_ListObjAppendElement(NULL, r, l);
    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < p->nnode; k++) {
	const SLNode *n = &p->node[k];
	Tcl_Obj *e = Tcl_NewListObj(0, NULL);
	const char *op = "?";

	switch (n->op) {
	case MD_VAR: op = "in"; break;
	case MD_CONST: op = "const"; break;
	case MD_NEG: op = "neg"; break;
	case MD_ADD: op = "+"; break;
	case MD_SUB: op = "-"; break;
	case MD_MUL: op = "*"; break;
	case MD_DIV: op = "/"; break;
	case MD_POW: op = "**"; break;
	case MD_F1: case MD_F2:
	    for (f = 0; tclTypeMapFuncs[f].name; f++) {
		if (tclTypeMapFuncs[f].fn == n->fn) {
		    op = tclTypeMapFuncs[f].name;
		    break;
		}
	    }
	    break;
	}
	Tcl_ListObjAppendElement(NULL, e, Tcl_NewStringObj(op, -1));
	if (n->op == MD_CONST) {
	    Tcl_ListObjAppendElement(NULL, e, Tcl_NewDoubleObj(n->k));
	} else {
	    Tcl_ListObjAppendElement(NULL, e, Tcl_NewIntObj(n->a));
	    if (n->b >= 0) {
		Tcl_ListObjAppendElement(NULL, e, Tcl_NewIntObj(n->b));
	    }
	}
	Tcl_ListObjAppendElement(NULL, l, e);
    }
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("nodes", -1));
    Tcl_ListObjAppendElement(NULL, r, l);
    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < p->nleaf; k++) {
	Tcl_ListObjAppendElement(NULL, l, Tcl_NewIntObj(p->leaf[k].root));
    }
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("leaves", -1));
    Tcl_ListObjAppendElement(NULL, r, l);
    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < p->ndep; k++) {
	if (p->dep[k].cmd != NULL) {
	    Tcl_ListObjAppendElement(NULL, l, p->dep[k].name);
	}
    }
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("inlined", -1));
    Tcl_ListObjAppendElement(NULL, r, l);
    return r;
}

/* ::tcl::unsupported::straight PROC : la procédure s'exécute-t-elle en
 * ligne droite ? {1 inputs N parts M} ou {0 why TEXTE ?part TEXTE?} */
int
TclTypeStraightObjCmd(TCL_UNUSED(void *), Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Proc *procPtr;
    TclTypedSig *sig;
    SLProg *p;
    size_t uid, gen = 0;
    Tcl_Obj *r;
    int graph = 0;

    if (objc == 3 && strcmp(Tcl_GetString(objv[1]), "-graph") == 0) {
	graph = 1;
	objv++;
	objc--;
    }
    if (objc != 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "?-graph? procName");
	return TCL_ERROR;
    }
    procPtr = TclFindProc((Interp *) interp, Tcl_GetString(objv[1]));
    if (procPtr == NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("\"%s\" isn't a procedure",
		Tcl_GetString(objv[1])));
	return TCL_ERROR;
    }
    sig = (TclTypedSig *) procPtr->typedSig;
    r = Tcl_NewListObj(0, NULL);
    if (sig == NULL) {
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(0));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("why", 3));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		"not a typed procedure", -1));
	Tcl_SetObjResult(interp, r);
	return TCL_OK;
    }
    (void) TclTypesGeneration(interp, &uid, &gen);
    SLProcCompiled(interp, procPtr, Tcl_GetString(objv[1]));
    p = SLGet(interp, sig, procPtr->bodyPtr,
	    (Tcl_Namespace *) procPtr->cmdPtr->nsPtr, gen, 0);
    if (p == NULL) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj("0 why busy", -1));
	return TCL_OK;
    }
    if (graph && p->ok) {
	Tcl_SetObjResult(interp, SLGraphObj(sig, p));
	return TCL_OK;
    }
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(p->ok));
    if (p->ok) {
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("inputs", 6));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(p->nin));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("parts", 5));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(p->nleaf));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("ops", 3));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(p->nops));
	if (p->ndep > 0) {
	    int k, nc = 0;

	    for (k = 0; k < p->ndep; k++) {
		nc += (p->dep[k].cmd != NULL);
	    }
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("inlined", 7));
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewIntObj(nc));
	}
    } else {
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("why", 3));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
		p->why != NULL ? p->why : "?", -1));
	if (p->whyLeaf != NULL) {
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("part", 4));
	    Tcl_ListObjAppendElement(NULL, r, p->whyLeaf);
	}
    }
    Tcl_SetObjResult(interp, r);
    return TCL_OK;
}

/* v18m : le nombre au chemin en rangs de ip dans le contenu v (une
 * collection typée en objets ; un niveau en cases de scalaires lu dans sa
 * case) ; 0 si ce n'est pas un double à cet endroit */
static int
SLReadObj(Tcl_Obj *v, const SLInput *ip, double *out)
{
    Tcl_Obj *cur = v, **ev;
    Tcl_Size n;
    int k;
    MNum m;

    for (k = 0; k < ip->npix; k++) {
	const unsigned char *cd;
	Tcl_Size cl;
	size_t cs;
	int ck, cz;

	cur = TCL_ANNOT_CONTENT(cur);
	if (k == ip->npix - 1
		&& TclCompactScalarInfo(cur, &cl, &cd, &cs, &ck, &cz)) {
	    if (ip->pix[k] >= cl
		    || !TclTypeVecCellNum(cd + (size_t) ip->pix[k] * cs, ck, cz, &m)
		    || m.isD != 1) {
		return 0;
	    }
	    *out = m.d;
	    return 1;
	}
	if (!TclHasInternalRep(cur, &tclListType)
		|| Tcl_ListObjGetElements(NULL, cur, &n, &ev) != TCL_OK
		|| ip->pix[k] >= n) {
	    return 0;
	}
	cur = ev[ip->pix[k]];
    }
    if (!TclTypeMNumOf(TCL_ANNOT_CONTENT(cur), &m) || m.isD != 1) {
	return 0;
    }
    *out = m.d;
    return 1;
}

static int SLRun(Tcl_Interp *interp, void *sigv, Tcl_Obj *bodyPtr,
	Tcl_Obj *const words[], Tcl_Size nwords, int *triedPtr);
static int SLReadObj(Tcl_Obj *v, const SLInput *ip, double *out);
static int SLFlatProduct(const SLProg *p, const TclTypedSig *sig);

/* v18m : l'entrée ip, lue dans la valeur o de son champ ; 0 si elle n'y
 * est pas (le corps s'exécute) */
static int
SLReadInput(const SLInput *ip, Tcl_Obj *o, double *x)
{
    if (ip->cell) {
	const unsigned char *data;
	Tcl_Size n;
	size_t stride;
	Tcl_Obj *v;
	TclType *vt;

	if (!TclIsAnnotated(o) || !TclAnnotIsSettled(o)
		|| TclAnnotInfo(o, &v, &vt, NULL, NULL) != 1) {
	    return 0;
	}
	if (ip->lay == NULL
		|| !TclCompactCellsOf(v, ip->lay, &data, &n, &stride)) {
	    /* v18m : une collection typée en objets : le chemin en rangs,
	     * niveau par niveau (une ligne en cases lue dans sa case) */
	    return SLReadObj(v, ip, x);
	}
	if (ip->idx >= n) {
	    return 0;
	}
	data += (size_t) ip->idx * stride + ip->off;
	if (ip->size == 4) {
	    float f;

	    memcpy(&f, data, 4);
	    *x = (double) f;
	} else {
	    memcpy(x, data, 8);
	}
	return 1;
    } else {
	MNum m;

	if (!TclTypeMNumOf(TCL_ANNOT_CONTENT(o), &m) || m.isD != 1) {
	    return 0;
	}
	*x = m.d;
	return 1;
    }
}

/* v18m : la valeur rendue, faite des feuilles out (une référence propre),
 * ou NULL (le corps s'exécute) */
static Tcl_Obj *
SLResultObj(Tcl_Interp *interp, TclTypedSig *sig, const SLProg *p,
	const double *out)
{
    Tcl_Obj *res = NULL;
    int k;

    if (p->cells) {
	res = TclCompactNewDoubles(interp, p->retTp, out, p->nelem);
    } else if (p->retTp->kind == TCLT_DOUBLE && sig->unfold == 0) {
	/* un double simple : la valeur typée, comme la liaison d'un
	 * {double} (le cas rapide de TclTypeDeclareTypedTp) */
	res = TclNewAnnotatedShared(interp, p->retTp, -1,
		Tcl_NewDoubleObj(out[0]));
    } else if (SLFlatProduct(p, sig)) {
	/* un produit de flottants simples ({cplx}) : la valeur typée faite
	 * directement (ce que TclTypeScalarProductQuick ferait de la liste) */
	Tcl_Obj *ev[16];

	for (k = 0; k < p->nleaf; k++) {
	    ev[k] = Tcl_NewDoubleObj(out[k]);
	}
	res = TclNewAnnotatedOwn(Tcl_NewListObj(p->nleaf, ev),
		TclTypeRefFor(interp, p->retTp, -1));
    } else {
	/* en listes, puis le même retour typé que le corps ordinaire */
	int pos = 0;
	Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	Tcl_SetObjResult(interp, SLBuild(p, out, &pos));
	if (TclTypedProcReturn(interp, sig, TCL_OK) == TCL_OK) {
	    res = Tcl_GetObjResult(interp);
	    Tcl_IncrRefCount(res);
	}
	Tcl_RestoreInterpState(interp, st);
	return res;
    }
    if (res != NULL) {
	Tcl_IncrRefCount(res);
    }
    return res;
}

/*
 * v18m : le programme en ligne droite du corps, à jour : compilé si le
 * corps, la génération des types ou une procédure développée a changé.
 * NULL pendant sa propre compilation (un appel récursif).
 */
static SLProg *
SLGet(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Obj *bodyPtr,
	Tcl_Namespace *ns, size_t gen, int depth)
{
    SLProg *p = (SLProg *) sig->slp;

    if (sig->slBusy) {
	return NULL;
    }
    if (p != NULL && p->body != bodyPtr && p->gen == gen) {
	/* (une copie de la procédure partage la signature : même texte,
	 * même programme) */
	Tcl_Size l1, l2;
	const char *t1 = Tcl_GetStringFromObj(p->body, &l1);
	const char *t2 = Tcl_GetStringFromObj(bodyPtr, &l2);

	if (l1 == l2 && memcmp(t1, t2, (size_t) l1) == 0) {
	    Tcl_IncrRefCount(bodyPtr);
	    Tcl_DecrRefCount(p->body);
	    p->body = bodyPtr;
	}
    }
    if (p != NULL && p->body == bodyPtr && p->gen == gen
	    && (p->ndep == 0 || SLDepsOk(interp, p))) {
	return p;
    }
    sig->slp = NULL;
    SLFree(p);
    sig->slBusy = 1;
    p = SLCompile(interp, sig, bodyPtr, gen, ns, depth);
    sig->slBusy = 0;
    if (sig->slp != NULL) {
	SLFree((SLProg *) sig->slp);
    }
    sig->slp = p;
    return p;
}

/* Le retour est-il un produit de champs double simples, sans dépliage ? */
static int
SLFlatProduct(const SLProg *p, const TclTypedSig *sig)
{
    const TclType *rt = p->retTp;
    Tcl_Size i;

    if (sig->unfold != 0 || rt == NULL || rt->kind != TCLT_PRODUCT
	    || rt->compactWanted || rt->binTag != NULL
	    || rt->nfields != p->nleaf || rt->nfields == 0
	    || rt->nfields > 16) {
	return 0;
    }
    for (i = 0; i < rt->nfields; i++) {
	const TclType *ft = rt->fields[i].type;

	if (ft == NULL || ft->kind != TCLT_DOUBLE || ft->binLink != NULL
		|| ft->pred != NULL) {
	    return 0;
	}
    }
    return 1;
}

int
TclTypedProcStraight(Tcl_Interp *interp, void *sigv, Tcl_Obj *bodyPtr)
{
    return SLRun(interp, sigv, bodyPtr, NULL, 0, NULL);
}

/*
 * v18m : la ligne droite AVANT la liaison des arguments, sur les mots de
 * l'appel : seulement pour un appel simple (que des champs positionnels, le
 * bon nombre de mots) dont chaque entrée est déjà du type de son champ (une
 * valeur typée réglée de ce type, ou un nombre flottant pour un {double}).
 * Aucune locale n'est déclarée. TCL_OK : le résultat est posé ;
 * TCL_CONTINUE : lier comme d'habitude (*triedPtr : le calcul a été tenté et
 * refusé, inutile de recommencer après la liaison).
 */
static Tcl_Obj *SLWordOf(Tcl_Interp *interp, TclTypedSig *sig,
	Tcl_Size arg, Tcl_Obj *const words[], Tcl_Size nwords, size_t gen);

/* v18m : la valeur o entre-t-elle telle quelle dans le champ a (ce que la
 * liaison accepterait sans rien changer) ? Une valeur typée réglée de ce
 * type même, ou un nombre flottant nu pour un {double} simple (un entier
 * passe par la liaison) */
static int
SLWordCheck(Tcl_Interp *interp, TypedArg *a, Tcl_Obj *o, size_t gen)
{
    TclType *vt = NULL;

    if (a->ctp == NULL || a->ctpGen != gen) {
	a->ctp = TclAnnotTypeOf(interp, a->typeText);
	a->ctpGen = gen;
    }
    if (a->ctp == NULL) {
	return 0;
    }
    if (TclIsAnnotated(o)) {
	/* le raccourci de TclTypeDeclareTypedTp : réglée, et de ce type même */
	return TclAnnotIsSettled(o)
		&& TclAnnotInfo(o, NULL, &vt, NULL, NULL) == 1
		&& vt == a->ctp;
    }
    if (a->ctp->kind == TCLT_DOUBLE && !a->ctp->nominal
	    && a->ctp->binLink == NULL && a->ctp->pred == NULL) {
	MNum m;

	return TclTypeMNumOf(o, &m) && m.isD == 1;
    }
    return 0;
}

int
TclTypedProcStraightArgs(Tcl_Interp *interp, void *sigv, Tcl_Obj *bodyPtr,
	Tcl_Size objc, Tcl_Obj *const objv[], int *triedPtr)
{
    TclTypedSig *sig = (TclTypedSig *) sigv;
    Tcl_Size j;

    *triedPtr = 0;
    if (sig == NULL || sig->n <= 0 || sig->nopts > 0 || sig->vpos >= 0
	    || sig->rest || sig->npos != sig->n || objc != sig->npos) {
	return TCL_CONTINUE;
    }
    for (j = 0; j < sig->n; j++) {
	if (sig->a[j].isVar || sig->a[j].optKind != OPT_NONE) {
	    return TCL_CONTINUE;
	}
    }
    {
	/* chaque mot du type de son champ, même ceux que le calcul ne lit
	 * pas (la liaison les vérifierait) */
	size_t uid, gen = 0;

	(void) TclTypesGeneration(interp, &uid, &gen);
	for (j = 0; j < sig->npos; j++) {
	    if (SLWordOf(interp, sig, sig->pos[j], objv, objc, gen) == NULL) {
		return TCL_CONTINUE;
	    }
	}
    }
    return SLRun(interp, sigv, bodyPtr, objv, objc, triedPtr);
}

/* Le mot d'appel de l'entrée ip, s'il est déjà du type de son champ. */
static Tcl_Obj *
SLWordOf(Tcl_Interp *interp, TclTypedSig *sig, Tcl_Size arg,
	Tcl_Obj *const words[], Tcl_Size nwords, size_t gen)
{
    TypedArg *a = &sig->a[arg];
    Tcl_Obj *o = NULL;
    TclType *vt = NULL;
    Tcl_Size j;

    for (j = 0; j < nwords; j++) {
	if (sig->pos[j] == arg) {
	    o = words[j];
	    break;
	}
    }
    if (o == NULL) {
	return NULL;
    }
    (void) vt;
    return SLWordCheck(interp, a, o, gen) ? o : NULL;
}

static int
SLRun(Tcl_Interp *interp, void *sigv, Tcl_Obj *bodyPtr,
	Tcl_Obj *const words[], Tcl_Size nwords, int *triedPtr)
{
    Interp *iPtr = (Interp *) interp;
    TclTypedSig *sig = (TclTypedSig *) sigv;
    SLProg *p;
    size_t uid, gen = 0;
    double inbuf[64], outbuf[64], valbuf[256], *in = inbuf, *out = outbuf;
    double *val = valbuf;
    int k, rc = TCL_CONTINUE;
    Tcl_Obj *res;

    if (sig == NULL || sig->retText == NULL || bodyPtr == NULL
	    || iPtr->tracePtr != NULL || iPtr->tracesForbiddingInline > 0
	    || TclTypeOpsMode() == TCL_TYPE_OPS_OFF
	    || TclTypeVecEnv(VEC_ENV_NOSTRAIGHT)
	    || Tcl_LimitTypeEnabled(interp, TCL_LIMIT_COMMANDS)
	    || Tcl_LimitTypeEnabled(interp, TCL_LIMIT_TIME)) {
	return TCL_CONTINUE;
    }
    (void) TclTypesGeneration(interp, &uid, &gen);
    p = SLGet(interp, sig, bodyPtr,
	    (Tcl_Namespace *) iPtr->varFramePtr->nsPtr, gen, 0);
    if (p == NULL || !p->ok) {
	return TCL_CONTINUE;
    }
    for (k = 0; k < p->ndep; k++) {
	if (p->dep[k].cmd != NULL && p->dep[k].cmd->tracePtr != NULL) {
	    return TCL_CONTINUE;	/* une trace d'exécution sur f : le corps
					 * l'appellera */
	}
    }
    if (p->nin > 64) {
	in = (double *) Tcl_Alloc(p->nin * sizeof(double));
    }
    if (p->nleaf > 64) {
	out = (double *) Tcl_Alloc(p->nleaf * sizeof(double));
    }
    for (k = 0; k < p->nin; k++) {
	const SLInput *ip = &p->in[k];
	Tcl_Obj *o;

	if (words != NULL) {
	    /* (chaque mot déjà vérifié : TclTypedProcStraightArgs) */
	    Tcl_Size j = SLPosOf(sig, ip->arg);

	    if (j < 0 || j >= nwords) {
		goto done;
	    }
	    o = words[j];
	} else {
	    Var *var = TclTypeFieldVar(interp, &sig->a[ip->arg]);

	    if (var == NULL || TclIsVarLink(var) || TclIsVarArray(var)
		    || !TclIsVarDirectReadable(var)
		    || (o = var->value.objPtr) == NULL) {
		goto done;
	    }
	}
	if (!SLReadInput(ip, o, &in[k])) {
	    goto done;
	}
    }
    if (triedPtr != NULL) {
	*triedPtr = 1;			/* les entrées lues : le calcul seul
					 * peut encore refuser */
    }
    if (p->nnode > 256) {
	val = (double *) Tcl_Alloc(p->nnode * sizeof(double));
    }
    if (!SLNodesRun(p, in, val)) {
	goto done;			/* non fini, division par zéro... */
    }
    for (k = 0; k < p->nleaf; k++) {
	out[k] = val[p->leaf[k].root];
    }
    if ((res = SLResultObj(interp, sig, p, out)) != NULL) {
	TclTypeSetRet(interp, sig, res);
	Tcl_DecrRefCount(res);
	rc = TCL_OK;
    }
  done:
    if (in != inbuf) {
	Tcl_Free(in);
    }
    if (out != outbuf) {
	Tcl_Free(out);
    }
    if (val != valbuf) {
	Tcl_Free(val);
    }
    return rc;
}

/*
 * v18m : la vectorisation d'une procédure en ligne droite sur une
 * collection : lmap x $L {f ARG ...}, f une procédure typée en ligne droite
 * (avec ce qu'elle développe), x un de ses arguments, les autres des
 * variables (lues une fois : le corps est pur) ou des nombres. Le graphe de
 * f est calculé par blocs de VPC_LANES éléments, nœud par nœud sur tout le
 * bloc ; chaque résultat est fait comme f le rendrait. Le sens de la boucle
 * est gardé : chaque élément doit entrer tel quel dans son champ (comme la
 * ligne droite avant la liaison), et au moindre écart (un élément d'un autre
 * type, un calcul refusé, une trace) rien n'est fait, la boucle ordinaire
 * s'exécute. À la fin, x vaut le dernier élément, comme après la boucle.
 */

#define VPC_LANES 32
#define VPC_MIN 4

typedef struct VecPCall {
    Tcl_Obj *name;		/* la commande */
    int nw;			/* ses arguments */
    int kind[16];		/* 0 : $var ; 1 : un littéral */
    Tcl_Obj *word[16];		/* le nom de la variable, ou le littéral */
} VecPCall;

void
TclTypeVecPCallFree(void *pv)
{
    VecPCall *pc = (VecPCall *) pv;
    int k;

    if (pc == NULL) {
	return;
    }
    Tcl_DecrRefCount(pc->name);
    for (k = 0; k < pc->nw; k++) {
	Tcl_DecrRefCount(pc->word[k]);
    }
    Tcl_Free(pc);
}

/* le corps : une seule commande, f $a 2.0 $b ... ; NULL sinon */
static VecPCall *
VecPCallParse(const char *body, Tcl_Size len)
{
    Tcl_Parse parse;
    Tcl_Token *w;
    VecPCall *pc;
    const char *end;
    int k;

    if (Tcl_ParseCommand(NULL, body, len, 0, &parse) != TCL_OK) {
	return NULL;
    }
    end = parse.commandStart + parse.commandSize;
    if (parse.numWords < 2 || parse.numWords > 17
	    || TclParseAllWhiteSpace(end, (body + len) - end)
		!= (body + len) - end
	    || parse.tokenPtr->type != TCL_TOKEN_SIMPLE_WORD) {
	Tcl_FreeParse(&parse);
	return NULL;
    }
    pc = (VecPCall *) Tcl_Alloc(sizeof(VecPCall));
    memset(pc, 0, sizeof(VecPCall));
    w = parse.tokenPtr;
    pc->name = Tcl_NewStringObj(w[1].start, w[1].size);
    Tcl_IncrRefCount(pc->name);
    w += w->numComponents + 1;
    for (k = 1; k < parse.numWords; k++) {
	Tcl_Token *c = w + 1;

	if (w->type == TCL_TOKEN_SIMPLE_WORD) {
	    pc->kind[pc->nw] = 1;
	    pc->word[pc->nw] = Tcl_NewStringObj(c->start, c->size);
	} else if (w->type == TCL_TOKEN_WORD && w->numComponents == 2
		&& c->type == TCL_TOKEN_VARIABLE && c->numComponents == 1
		&& c[1].type == TCL_TOKEN_TEXT) {
	    pc->kind[pc->nw] = 0;
	    pc->word[pc->nw] = Tcl_NewStringObj(c[1].start, c[1].size);
	} else {
	    Tcl_FreeParse(&parse);
	    TclTypeVecPCallFree(pc);
	    return NULL;
	}
	Tcl_IncrRefCount(pc->word[pc->nw]);
	pc->nw++;
	w += w->numComponents + 1;
    }
    Tcl_FreeParse(&parse);
    return pc;
}

/* (pour la compilation : la forme, et f une procédure typée maintenant) */
int
TclTypeVecPCallForm(Tcl_Interp *interp, const char *body, Tcl_Size len)
{
    VecPCall *pc = VecPCallParse(body, len);
    Tcl_Command cmd;
    Proc *proc;
    int ok;

    if (pc == NULL) {
	return 0;
    }
    cmd = Tcl_FindCommand(interp, Tcl_GetString(pc->name), NULL, 0);
    ok = cmd != NULL && (proc = TclIsProc((Command *) cmd)) != NULL
	    && proc->typedSig != NULL;
    TclTypeVecPCallFree(pc);
    return ok;
}

/* le graphe sur nl éléments (in : nin × VPC_LANES, val : nnode ×
 * VPC_LANES) ; 0 si un nœud refuse pour un élément */
static int
SLNodesRunN(const SLProg *p, const double *in, double *val, int nl)
{
    int i, l;

    for (i = 0; i < p->nnode; i++) {
	const SLNode *n = &p->node[i];
	double *r = val + (size_t) i * VPC_LANES;
	const double *x = (n->a >= 0) ? val + (size_t) n->a * VPC_LANES : NULL;
	const double *y = (n->b >= 0) ? val + (size_t) n->b * VPC_LANES : NULL;

	switch (n->op) {
	case MD_VAR:
	    memcpy(r, in + (size_t) n->a * VPC_LANES, nl * sizeof(double));
	    continue;
	case MD_CONST:
	    for (l = 0; l < nl; l++) {
		r[l] = n->k;
	    }
	    continue;
	case MD_NEG:
	    for (l = 0; l < nl; l++) {
		r[l] = -x[l];
	    }
	    continue;
	case MD_ADD:
	    for (l = 0; l < nl; l++) {
		r[l] = x[l] + y[l];
	    }
	    break;
	case MD_SUB:
	    for (l = 0; l < nl; l++) {
		r[l] = x[l] - y[l];
	    }
	    break;
	case MD_MUL:
	    for (l = 0; l < nl; l++) {
		r[l] = x[l] * y[l];
	    }
	    break;
	case MD_DIV:
	    for (l = 0; l < nl; l++) {
		if (y[l] == 0.0) {
		    return 0;
		}
		r[l] = x[l] / y[l];
	    }
	    break;
	default: {
	    /* les autres (puissance, fonctions) : un élément à la fois,
	     * exactement comme SLNodesRun */
	    SLProg one;
	    SLNode nd[3];
	    double v[3], in1[2];

	    for (l = 0; l < nl; l++) {
		memset(&one, 0, sizeof(one));
		nd[0].op = MD_VAR; nd[0].a = 0; nd[0].b = -1; nd[0].fn = 0;
		nd[1].op = MD_VAR; nd[1].a = 1; nd[1].b = -1; nd[1].fn = 0;
		nd[2] = *n;
		nd[2].a = 0;
		nd[2].b = (n->b >= 0) ? 1 : -1;
		in1[0] = x[l];
		in1[1] = (y != NULL) ? y[l] : 0.0;
		one.node = nd;
		one.nnode = 3;
		if (!SLNodesRun(&one, in1, v)) {
		    return 0;
		}
		r[l] = v[2];
	    }
	    continue;
	}
	}
	for (l = 0; l < nl; l++) {
	    if (isnan(r[l]) || isinf(r[l])) {
		return 0;
	    }
	}
    }
    return 1;
}

/* toutes les feuilles de la valeur o (une structure de type t en objets,
 * un niveau de scalaires en cases) dans buf, dans l'ordre ; 0 si l'une
 * n'est pas un double */
static int
SLFlatten(const TclType *t, Tcl_Obj *o, double *buf, int *pos, int depth)
{
    Tcl_Obj **ev;
    Tcl_Size cl, k, n;
    MNum m;

    if (depth > 8) {
	return 0;
    }
    o = TCL_ANNOT_CONTENT(o);
    if (t->kind == TCLT_DOUBLE) {
	if (!TclTypeMNumOf(o, &m) || m.isD != 1) {
	    return 0;
	}
	buf[(*pos)++] = m.d;
	return 1;
    }
    n = SLCount(t);
    if (t->kind == TCLT_LIST && t->elem->kind == TCLT_DOUBLE) {
	const unsigned char *cd;
	size_t cs;
	int ck, cz;

	if (TclCompactScalarInfo(o, &cl, &cd, &cs, &ck, &cz)) {
	    if (cl != n) {
		return 0;
	    }
	    for (k = 0; k < n; k++) {
		if (!TclTypeVecCellNum(cd + (size_t) k * cs, ck, cz, &m)
			|| m.isD != 1) {
		    return 0;
		}
		buf[(*pos)++] = m.d;
	    }
	    return 1;
	}
    }
    if (Tcl_ListObjGetElements(NULL, o, &cl, &ev) != TCL_OK || cl != n) {
	return 0;
    }
    for (k = 0; k < n; k++) {
	const TclType *ct = SLChild(t, (int) k);
	Tcl_Obj *e = ev[k];

	if (ct->kind == TCLT_DOUBLE) {
	    /* (une feuille : sans appel, le plus souvent un double) */
	    e = TCL_ANNOT_CONTENT(e);
	    if (e->typePtr == &tclDoubleType
		    && !isnan(e->internalRep.doubleValue)) {
		buf[(*pos)++] = e->internalRep.doubleValue;
		continue;
	    }
	    if (!TclTypeMNumOf(e, &m) || m.isD != 1) {
		return 0;
	    }
	    buf[(*pos)++] = m.d;
	    continue;
	}
	if (!SLFlatten(ct, e, buf, pos, depth + 1)) {
	    return 0;
	}
    }
    return 1;
}

int
TclTypeVecProcLoop(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Interp *iPtr = (Interp *) interp;
    VecSlot *sl;
    VecPCall *pc;
    Tcl_Obj **vv, **ev, *inv[16], *res = NULL, *varName = NULL;
    Tcl_Size nv, n, i, k;
    Tcl_Command cmd;
    Proc *cproc;
    TclTypedSig *csig;
    SLProg *p;
    size_t uid, gen = 0;
    int loopArg[16], rc = TCL_CONTINUE, l, nl, *flatOff = NULL;
    int fsize[16];
    TclType *ctp[16];
    double *in = NULL, *val = NULL, out[64], *fbuf[16] = {NULL};

    if (!isLmap || objc != 4 || TclTypeOpsMode() == TCL_TYPE_OPS_OFF
	    || TclTypeVecEnv(VEC_ENV_NOVECLOOP) || TclTypeVecEnv(VEC_ENV_NOSTRAIGHT)
	    || iPtr->tracePtr != NULL || iPtr->tracesForbiddingInline > 0) {
	return TCL_CONTINUE;
    }
    if (Tcl_ListObjGetElements(NULL, objv[1], &nv, &vv) != TCL_OK
	    || nv != 1) {
	return TCL_CONTINUE;
    }
    /* le nom copié : la liste des noms (un littéral) change de forme quand
     * le nom sert à chercher la variable, et libère ses éléments */
    {
	const char *vn = Tcl_GetString(vv[0]);

	if (strpbrk(vn, "{}()") != NULL) {
	    return TCL_CONTINUE;	/* typée, ou un élément de tableau */
	}
	varName = Tcl_NewStringObj(vn, -1);
	Tcl_IncrRefCount(varName);
    }
    sl = TclTypeVecSlotOf(interp, objv[3]);
    if (sl == NULL) {
	goto done;
    }
    if (sl->pcallKnown == 0) {
	Tcl_Size bl;
	const char *bs = Tcl_GetStringFromObj(objv[3], &bl);

	sl->pcall = VecPCallParse(bs, bl);
	sl->pcallKnown = 1;
    }
    pc = (VecPCall *) sl->pcall;
    if (pc == NULL || Tcl_ListObjGetElements(NULL, objv[2], &n, &ev)
	    != TCL_OK || n < VPC_MIN) {
	goto done;
    }
    /* f : une procédure typée, appelée comme le ferait le corps */
    cmd = Tcl_GetCommandFromObj(interp, pc->name);
    if (cmd == NULL || TclGetOriginalCommand(cmd) != NULL
	    || ((Command *) cmd)->tracePtr != NULL
	    || (cproc = TclIsProc((Command *) cmd)) == NULL
	    || (csig = (TclTypedSig *) cproc->typedSig) == NULL
	    || csig->n <= 0 || csig->nopts > 0 || csig->vpos >= 0
	    || csig->rest || csig->npos != csig->n || csig->unfold != 0
	    || pc->nw != csig->npos || csig->retText == NULL) {
	goto done;
    }
    for (k = 0; k < csig->n; k++) {
	if (csig->a[k].isVar || csig->a[k].optKind != OPT_NONE) {
	    goto done;
	}
    }
    if (!TclTypeVecPlainVar(interp, varName)) {
	goto done;			/* une trace (posée à chaque tour), un
					 * type, un contrat */
    }
    (void) TclTypesGeneration(interp, &uid, &gen);
    SLProcCompiled(interp, cproc, Tcl_GetString(pc->name));
    p = SLGet(interp, csig, cproc->bodyPtr,
	    (Tcl_Namespace *) cproc->cmdPtr->nsPtr, gen, 0);
    if (p == NULL || !p->ok || p->nleaf > 64) {
	goto done;
    }
    for (k = 0; k < p->ndep; k++) {
	if (p->dep[k].cmd != NULL && p->dep[k].cmd->tracePtr != NULL) {
	    goto done;
	}
    }
    /* les arguments : la variable de boucle, ou une valeur lue une fois */
    memset(inv, 0, sizeof(inv));
    for (k = 0; k < pc->nw; k++) {
	TypedArg *a = &csig->a[csig->pos[k]];

	loopArg[k] = (pc->kind[k] == 0 && strcmp(Tcl_GetString(pc->word[k]),
		Tcl_GetString(varName)) == 0);
	if (loopArg[k]) {
	    continue;
	}
	if (pc->kind[k] == 1) {
	    inv[k] = pc->word[k];
	} else {
	    /* lue une fois : sans trace (lue à chaque tour sinon) */
	    Var *varPtr, *arrayPtr = NULL;

	    varPtr = TclObjLookupVarEx(interp, pc->word[k], NULL, 0, NULL, 0,
		    0, &arrayPtr);
	    if (varPtr == NULL || TclIsVarArray(varPtr)
		    || TclIsVarTraced(varPtr)
		    || (arrayPtr != NULL && TclIsVarTraced(arrayPtr))) {
		goto done;
	    }
	    inv[k] = Tcl_ObjGetVar2(interp, pc->word[k], NULL, 0);
	}
	if (inv[k] == NULL || !SLWordCheck(interp, a, inv[k], gen)) {
	    Tcl_ResetResult(interp);
	    goto done;
	}
    }
    /* chaque élément, tel quel dans ses champs */
    for (k = 0; k < pc->nw; k++) {
	if (loopArg[k]) {
	    TypedArg *a = &csig->a[csig->pos[k]];

	    for (i = 0; i < n; i++) {
		if (!SLWordCheck(interp, a, ev[i], gen)) {
		    goto done;
		}
	    }
	}
    }
    /* chaque entrée d'un argument de boucle : son rang parmi les feuilles
     * de l'argument (une valeur en objets est lue d'un coup) */
    memset(fbuf, 0, sizeof(fbuf));
    flatOff = (int *) Tcl_Alloc(((size_t) p->nin + 1) * sizeof(int));
    for (k = 0; k < pc->nw; k++) {
	ctp[k] = loopArg[k] ? csig->a[csig->pos[k]].ctp : NULL;
	fsize[k] = (ctp[k] != NULL && ctp[k]->kind != TCLT_DOUBLE)
		? SLFlatSize(ctp[k], 0) : -1;
	if (fsize[k] > 0) {
	    fbuf[k] = (double *) Tcl_Alloc((size_t) fsize[k] * VPC_LANES
		    * sizeof(double));
	}
    }
    for (k = 0; k < p->nin; k++) {
	const SLInput *ip = &p->in[k];
	Tcl_Size j = SLPosOf(csig, ip->arg);
	int off;

	flatOff[k] = -1;
	if (j >= 0 && loopArg[j] && fbuf[j] != NULL && ip->path != NULL
		&& SLTypeAt(ctp[j], ip->path, (Tcl_Size) strlen(ip->path),
		    &off) != NULL && off < fsize[j]) {
	    flatOff[k] = off;
	}
    }
    in = (double *) Tcl_Alloc(((size_t) p->nin + 1) * VPC_LANES
	    * sizeof(double));
    val = (double *) Tcl_Alloc(((size_t) p->nnode + 1) * VPC_LANES
	    * sizeof(double));
    res = Tcl_NewListObj(n, NULL);
    Tcl_IncrRefCount(res);
    for (i = 0; i < n; i += nl) {
	int fok[16][VPC_LANES];

	nl = (int) ((n - i < VPC_LANES) ? n - i : VPC_LANES);
	/* les valeurs en objets, à plat */
	for (k = 0; k < pc->nw; k++) {
	    for (l = 0; l < nl; l++) {
		int pos = 0;

		fok[k][l] = fbuf[k] != NULL && SLFlatten(ctp[k], ev[i + l],
			fbuf[k] + (size_t) l * fsize[k], &pos, 0);
	    }
	}
	for (k = 0; k < p->nin; k++) {
	    const SLInput *ip = &p->in[k];
	    Tcl_Size j = SLPosOf(csig, ip->arg);

	    if (j < 0) {
		goto done;
	    }
	    for (l = 0; l < nl; l++) {
		Tcl_Obj *o = loopArg[j] ? ev[i + l] : inv[j];

		if (flatOff[k] >= 0 && fok[j][l]) {
		    in[(size_t) k * VPC_LANES + l] =
			    fbuf[j][(size_t) l * fsize[j] + flatOff[k]];
		} else if (!SLReadInput(ip, o,
			in + (size_t) k * VPC_LANES + l)) {
		    goto done;
		}
	    }
	}
	if (!SLNodesRunN(p, in, val, nl)) {
	    goto done;
	}
	for (l = 0; l < nl; l++) {
	    Tcl_Obj *r;

	    for (k = 0; k < p->nleaf; k++) {
		out[k] = val[(size_t) p->leaf[k].root * VPC_LANES + l];
	    }
	    if ((r = SLResultObj(interp, csig, p, out)) == NULL) {
		goto done;
	    }
	    Tcl_ListObjAppendElement(NULL, res, r);
	    Tcl_DecrRefCount(r);
	}
    }
    /* la variable de boucle : le dernier élément, comme après la boucle */
    if (Tcl_ObjSetVar2(interp, varName, NULL, ev[n - 1], TCL_LEAVE_ERR_MSG)
	    == NULL) {
	rc = TCL_ERROR;
	goto done;
    }
    Tcl_SetObjResult(interp, res);
    rc = TCL_OK;
  done:
    if (varName != NULL) {
	Tcl_DecrRefCount(varName);
    }
    if (res != NULL) {
	Tcl_DecrRefCount(res);
    }
    if (in != NULL) {
	Tcl_Free(in);
    }
    if (val != NULL) {
	Tcl_Free(val);
    }
    if (flatOff != NULL) {
	Tcl_Free(flatOff);
    }
    for (k = 0; k < 16; k++) {
	if (fbuf[k] != NULL) {
	    Tcl_Free(fbuf[k]);
	}
    }
    return rc;
}

/*
 * v18n (4 décembre) : la vectorisation du graphe d'un corps de lmap.
 *
 *     lmap F $FT G $GT {( vonmises([hooke [green $F]]) + $k * [norm $G] )}
 *     lmap F $FT {vonmises $F 0.3}
 *
 * Le corps (une expression entre parenthèses, ou une seule commande, lue
 * comme ([commande])) devient un graphe, fait comme le corps d'une
 * procédure typée en ligne droite : graphe de forme de l'arbre canonique,
 * procédures développées, partage. Ses entrées : les variables de boucle
 * (une valeur par voie) et les autres variables lues (une fois, la même sur
 * toutes les voies). Une signature est faite pour lui : chaque variable un
 * champ, du type de sa valeur (le type d'une valeur typée réglée, ou
 * double pour un flottant nu) ; le retour, celui de la procédure appelée si
 * le résultat est un appel, sinon un double neuf (une opération, jamais un
 * opérande rendu tel quel). Le graphe tourne par blocs de VPC_LANES
 * éléments. Au moindre écart (un élément d'un autre type, un calcul refusé,
 * une trace, des listes de longueurs diverses), rien n'est fait : la
 * boucle ordinaire s'exécute. Après : chaque variable de boucle vaut son
 * dernier élément. Seulement si le corps appelle une procédure (le reste
 * est la voie de type map) et sans instruction (x = E ; : les variables
 * affectées seraient à écrire après la boucle).
 */

#define VG_MAXV 16		/* variables (de boucle et lues) */

typedef struct VecGraph {
    int refs, dead;
    SLShape *sh;		/* le graphe de forme du corps */
    Tcl_Obj *body;		/* le corps lu comme expression */
    int nref;			/* les noms lus ($x) */
    Tcl_Obj *ref[VG_MAXV];
    Tcl_Obj *retCmd;		/* le résultat est cet appel, ou NULL */
    int nasg;			/* les noms affectés par les instructions
				 * (écrits après la boucle) */
    Tcl_Obj *asg[VG_MAXV];
    int nin;			/* v18n : lmap v $L {lmap w $M {corps}} : le
				 * graphe est celui du corps intérieur ; ses
				 * variables w (et leurs listes M, lues une
				 * fois), 0 sinon */
    Tcl_Obj *inVar[VG_MAXV], *inList[VG_MAXV];
    int isFold;			/* v18n : le corps d'un foreach et ses plis */
    int nfold;
    Tcl_Obj *fvar[VG_MAXV];	/* (les variables d'état) */
    int fop[VG_MAXV], ffirst[VG_MAXV];
    /* le programme, pour une clé (types des champs, retour) */
    Tcl_Obj *key;
    size_t gen;
    TclTypedSig *sig;
    SLProg *p;
} VecGraph;

static void
VecGraphDrop(VecGraph *g)
{
    if (g->p != NULL) {
	SLFree(g->p);
	g->p = NULL;
    }
    if (g->sig != NULL) {
	TclTypedSigRelease(g->sig);
	g->sig = NULL;
    }
    if (g->key != NULL) {
	Tcl_DecrRefCount(g->key);
	g->key = NULL;
    }
}

void
TclTypeVecGraphFreeAny(void *pv)
{
    VecGraph *g = (VecGraph *) pv;
    int k;

    if (g == NULL || g == (VecGraph *) INT2PTR(1)) {
	return;
    }
    if (g->refs > 0) {
	g->dead = 1;			/* libéré à la fin de l'appel */
	return;
    }
    VecGraphDrop(g);
    if (g->sh != NULL) {
	SHRelease(g->sh);
    }
    if (g->body != NULL) {
	Tcl_DecrRefCount(g->body);
    }
    for (k = 0; k < g->nref; k++) {
	Tcl_DecrRefCount(g->ref[k]);
    }
    for (k = 0; k < g->nasg; k++) {
	Tcl_DecrRefCount(g->asg[k]);
    }
    for (k = 0; k < g->nin; k++) {
	Tcl_DecrRefCount(g->inVar[k]);
	Tcl_DecrRefCount(g->inList[k]);
    }
    for (k = 0; k < g->nfold; k++) {
	Tcl_DecrRefCount(g->fvar[k]);
    }
    if (g->retCmd != NULL) {
	Tcl_DecrRefCount(g->retCmd);
    }
    Tcl_Free(g);
}

/* le résultat du noeud est-il toujours une valeur neuve (comme TclTypeMFresh) ? */
static int
VecGraphFresh(const SLShape *sh, int i, int depth)
{
    const SHNode *nd;

    if (i < 0 || i >= sh->nnode || depth > 64) {
	return 0;
    }
    nd = &sh->node[i];
    switch (nd->op) {
    case SH_POS:
	return VecGraphFresh(sh, nd->a, depth + 1);
    case MD_ADD: case MD_SUB: case MD_MUL: case MD_DIV: case MD_POW:
    case MD_NEG:
	return 1;
    case MD_F1: case MD_F2:
	return !(nd->fn == MF_ABS || nd->fn == MF_DOUBLE || nd->fn == MF_INT
		|| nd->fn == MF_MIN || nd->fn == MF_MAX
		|| nd->fn == MF_ROUND);
    default:
	return 0;
    }
}

/* les noms d'un sous-graphe : lus (SH_REF, op = SH_REF) ou de motif
 * (SH_PNAME), ajoutés à la liste out (sans doublon) ; 0 si trop profond */
static int
VecGraphNames(const SLShape *sh, int i, int op, Tcl_Obj *out, int depth)
{
    const SHNode *nd;
    int j;

    if (i < 0 || i >= sh->nnode) {
	return 1;
    }
    if (depth > 200) {
	return 0;
    }
    nd = &sh->node[i];
    if (nd->op == op) {
	Tcl_Obj **ev;
	Tcl_Size ne, e;

	Tcl_ListObjGetElements(NULL, out, &ne, &ev);
	for (e = 0; e < ne; e++) {
	    if (strcmp(Tcl_GetString(ev[e]), Tcl_GetString(nd->name)) == 0) {
		return 1;
	    }
	}
	Tcl_ListObjAppendElement(NULL, out, nd->name);
	return 1;
    }
    if (nd->op == SH_REF || nd->op == SH_PNAME || nd->op == SH_INT
	    || nd->op == MD_CONST) {
	return 1;
    }
    if (nd->n > 0) {
	for (j = 0; j < nd->n; j++) {
	    if (!VecGraphNames(sh, sh->kid[nd->a + j], op, out, depth + 1)) {
		return 0;
	    }
	}
	return 1;
    }
    if (nd->op == SH_CALL || nd->op == SH_TUPLE) {
	return 1;			/* (sans fils) */
    }
    return VecGraphNames(sh, nd->a, op, out, depth + 1)
	    && VecGraphNames(sh, nd->b, op, out, depth + 1);
}

static int
VecGraphIn(Tcl_Obj *list, Tcl_Obj *name)
{
    Tcl_Obj **ev;
    Tcl_Size ne, e;

    Tcl_ListObjGetElements(NULL, list, &ne, &ev);
    for (e = 0; e < ne; e++) {
	if (strcmp(Tcl_GetString(ev[e]), Tcl_GetString(name)) == 0) {
	    return 1;
	}
    }
    return 0;
}

/* la forme du corps, lue une fois : NULL si ce n'est pas un graphe (pas
 * d'appel, hors de la ligne droite, une variable lue avant d'être
 * affectée...) */
/*
 * v18n (4 décembre) : foreach et ses plis. Le corps (une expression TIP 759)
 * est une suite d'instructions ; certaines sont des plis :
 *
 *     s = $s + E      s = E + $s      s = $s * E      s = E * $s
 *     s = min($s, E)  s = min(E, $s)  s = max($s, E)  s = max(E, $s)
 *
 * où E ne lit pas s. Chaque pli devient, dans un corps réécrit sur l'arbre
 * canonique, l'instruction VGfK = E ; le résultat du corps réécrit est le
 * tuple des VGfK (des noms que le corps ne doit pas employer). Le graphe de ce corps calcule donc les E de chaque
 * élément, par blocs ; les plis sont appliqués ensuite, en C, dans l'ordre
 * des éléments : chaque addition est celle de la boucle, le résultat est le
 * même au bit près. Une variable d'état ne doit être lue nulle part
 * ailleurs dans le corps (sinon l'état d'un tour servirait à un calcul
 * élément par élément) ; l'expression finale du corps, dont la valeur est
 * jetée, est gardée comme une instruction (ses erreurs comptent), sauf si
 * elle n'est que la lecture d'une variable d'état.
 */

static VecGraph *VecGraphBuild(Tcl_Interp *interp, const char *s,
	const char *e, int mode);

#define VG_FOLD_ADD 1
#define VG_FOLD_MUL 2
#define VG_FOLD_MIN 3
#define VG_FOLD_MAX 4

/* le sous-arbre t nomme-t-il la variable name (${name}, ${name(…)},
 * $name dans le texte d'une commande) ? par excès */
static int
VGMentions(Tcl_Obj *t, const char *name)
{
    const char *s = Tcl_GetString(t), *p;
    size_t nl = strlen(name);

    for (p = strchr(s, '$'); p != NULL; p = strchr(p + 1, '$')) {
	const char *q = p + 1;

	if (*q == '{') {
	    q++;
	}
	if (strncmp(q, name, nl) == 0 && !TclTypeMIdent(q[nl])) {
	    return 1;
	}
    }
    return 0;
}

/* la feuille t est-elle exactement ${name} ? */
static int
VGIsRef(Tcl_Obj *t, const char *name)
{
    Tcl_Size l;
    const char *s = Tcl_GetStringFromObj(t, &l);
    size_t nl = strlen(name);

    return (size_t) l == nl + 3 && s[0] == '$' && s[1] == '{'
	    && strncmp(s + 2, name, nl) == 0 && s[l - 1] == '}';
}

/* les parties d'une chaîne de « ; » (à gauche), dans l'ordre */
static int
VGFlatSemi(Tcl_Obj *t, Tcl_Obj *out, int depth)
{
    Tcl_Obj **ev;
    Tcl_Size n;

    if (depth > 400) {
	return 0;
    }
    if (Tcl_GetCharLength(t) == 0) {
	return 1;			/* (un ; final) */
    }
    if (Tcl_ListObjGetElements(NULL, t, &n, &ev) != TCL_OK) {
	return 0;
    }
    if (n == 3 && strcmp(Tcl_GetString(ev[1]), ";") == 0) {
	return VGFlatSemi(ev[0], out, depth + 1)
		&& VGFlatSemi(ev[2], out, depth + 1);
    }
    Tcl_ListObjAppendElement(NULL, out, t);
    return 1;
}

/*
 * La réécriture : le texte du corps réécrit, ou NULL (pas un pli, ou une
 * forme refusée). Les plis trouvés : nf, leurs variables, opérations et
 * ordres (first : $s est le premier opérande).
 */
static Tcl_Obj *
VGFoldRewrite(Tcl_Interp *interp, const char *s, Tcl_Size len, int *nfp,
	Tcl_Obj **fvar, int *fop, int *ffirst)
{
    Tcl_Parse parse;
    Tcl_Obj *t = NULL, *parts, **pv, *chain = NULL, *text = NULL;
    Tcl_Size np, k;
    int nf = 0, j, ok = 1;

    if (Tcl_ParseExpr(NULL, s, len, &parse) != TCL_OK) {
	return NULL;
    }
    if (parse.numTokens > 0) {
	t = TclTypeCEParseTok(NULL, parse.tokenPtr, 0, 0);
    }
    Tcl_FreeParse(&parse);
    if (t == NULL) {
	return NULL;
    }
    Tcl_IncrRefCount(t);
    parts = Tcl_NewObj();
    Tcl_IncrRefCount(parts);
    if (!VGFlatSemi(t, parts, 0)) {
	goto fail;
    }
    if (strstr(Tcl_GetString(t), "VGf") != NULL
	    || strstr(Tcl_GetString(t), "VGe") != NULL) {
	goto fail;			/* (nos noms : le corps les emploie) */
    }
    Tcl_ListObjGetElements(NULL, parts, &np, &pv);
    /* les plis */
    for (k = 0; k < np && ok; k++) {
	Tcl_Obj **ev, **vv, *E = NULL, *nw[3];
	Tcl_Size n, vn, nl;
	const char *name, *op;
	int kind = 0, first = 0;

	if (Tcl_ListObjGetElements(NULL, pv[k], &n, &ev) != TCL_OK || n != 3
		|| strcmp(Tcl_GetString(ev[1]), "=") != 0) {
	    continue;
	}
	name = Tcl_GetStringFromObj(ev[0], &nl);
	if (!TclTypeMName(name, nl) || Tcl_ListObjGetElements(NULL, ev[2], &vn, &vv)
		!= TCL_OK || vn != 3) {
	    continue;
	}
	op = Tcl_GetString(vv[1]);
	if ((strcmp(op, "+") == 0 || strcmp(op, "*") == 0)
		&& Tcl_GetCharLength(vv[0]) > 0) {
	    kind = (op[0] == '+') ? VG_FOLD_ADD : VG_FOLD_MUL;
	    if (VGIsRef(vv[0], name) && !VGMentions(vv[2], name)) {
		E = vv[2];
		first = 1;
	    } else if (VGIsRef(vv[2], name) && !VGMentions(vv[0], name)) {
		E = vv[0];
	    }
	} else if ((strcmp(op, "min") == 0 || strcmp(op, "max") == 0)
		&& Tcl_GetCharLength(vv[0]) == 0) {
	    Tcl_Obj **av;
	    Tcl_Size an;

	    kind = (op[1] == 'i') ? VG_FOLD_MIN : VG_FOLD_MAX;
	    if (Tcl_ListObjGetElements(NULL, vv[2], &an, &av) == TCL_OK
		    && an == 3 && strcmp(Tcl_GetString(av[1]), ",") == 0) {
		Tcl_Obj **a0;
		Tcl_Size a0n;

		/* (deux arguments : le premier n'est pas une chaîne de ,) */
		if (Tcl_ListObjGetElements(NULL, av[0], &a0n, &a0) == TCL_OK
			&& !(a0n == 3 && strcmp(Tcl_GetString(a0[1]), ",")
			== 0)) {
		    if (VGIsRef(av[0], name) && !VGMentions(av[2], name)) {
			E = av[2];
			first = 1;
		    } else if (VGIsRef(av[2], name)
			    && !VGMentions(av[0], name)) {
			E = av[0];
		    }
		}
	    }
	}
	if (E == NULL) {
	    continue;
	}
	if (nf == VG_MAXV) {
	    ok = 0;
	    break;
	}
	for (j = 0; j < nf; j++) {
	    if (strcmp(Tcl_GetString(fvar[j]), name) == 0) {
		ok = 0;			/* (deux plis du même état) */
	    }
	}
	fvar[nf] = Tcl_NewStringObj(name, nl);
	Tcl_IncrRefCount(fvar[nf]);
	fop[nf] = kind;
	ffirst[nf] = first;
	nw[0] = Tcl_ObjPrintf("VGf%d", nf);
	nw[1] = Tcl_NewStringObj("=", 1);
	nw[2] = E;
	{
	    Tcl_Obj *np1 = Tcl_NewListObj(3, nw);

	    Tcl_ListObjReplace(NULL, parts, k, 1, 1, &np1);
	}
	Tcl_ListObjGetElements(NULL, parts, &np, &pv);
	nf++;
    }
    if (!ok || nf == 0) {
	goto fail;
    }
    /* aucune variable d'état lue ailleurs ; la dernière partie, si ce
     * n'est pas une affectation, devient une instruction (ou disparaît :
     * la lecture d'un état) */
    for (k = 0; k < np && ok; k++) {
	Tcl_Obj **ev;
	Tcl_Size n;
	int isAsg = Tcl_ListObjGetElements(NULL, pv[k], &n, &ev) == TCL_OK
		&& n == 3 && strcmp(Tcl_GetString(ev[1]), "=") == 0;
	Tcl_Obj *val = isAsg ? ev[2] : pv[k], *part = pv[k];

	if (!isAsg) {
	    for (j = 0; j < nf; j++) {
		if (VGIsRef(pv[k], Tcl_GetString(fvar[j]))) {
		    break;
		}
	    }
	    if (j < nf) {
		continue;		/* (la lecture d'un état : jetée) */
	    }
	    if (k < np - 1) {
		ok = 0;			/* (une expression au milieu) */
		break;
	    }
	    {
		Tcl_Obj *nw[3];

		nw[0] = Tcl_NewStringObj("VGe", -1);
		nw[1] = Tcl_NewStringObj("=", 1);
		nw[2] = pv[k];
		part = Tcl_NewListObj(3, nw);
	    }
	} else {
	    /* (un état affecté hors de son pli : non) */
	    for (j = 0; j < nf; j++) {
		if (strcmp(Tcl_GetString(ev[0]), Tcl_GetString(fvar[j]))
			== 0) {
		    ok = 0;
		}
	    }
	}
	for (j = 0; j < nf && ok; j++) {
	    if (VGMentions(val, Tcl_GetString(fvar[j]))) {
		ok = 0;
	    }
	}
	if (!ok) {
	    break;
	}
	if (chain == NULL) {
	    chain = part;
	} else {
	    Tcl_Obj *nw[3];

	    nw[0] = chain;
	    nw[1] = Tcl_NewStringObj(";", 1);
	    nw[2] = part;
	    chain = Tcl_NewListObj(3, nw);
	}
    }
    if (!ok || chain == NULL) {
	if (chain != NULL) {
	    Tcl_DecrRefCount(Tcl_NewListObj(1, &chain));
	}
	goto fail;
    }
    /* le résultat : les E, dans l'ordre des plis */
    {
	Tcl_Obj *res = NULL, *nw[3];

	for (j = 0; j < nf; j++) {
	    Tcl_Obj *r = Tcl_ObjPrintf("${VGf%d}", j);

	    if (res == NULL) {
		res = r;
	    } else {
		nw[0] = res;
		nw[1] = Tcl_NewStringObj(",", 1);
		nw[2] = r;
		res = Tcl_NewListObj(3, nw);
	    }
	}
	if (nf > 1) {
	    nw[0] = Tcl_NewObj();
	    nw[1] = Tcl_NewStringObj("()", 2);
	    nw[2] = res;
	    res = Tcl_NewListObj(3, nw);
	}
	nw[0] = chain;
	nw[1] = Tcl_NewStringObj(";", 1);
	nw[2] = res;
	chain = Tcl_NewListObj(3, nw);
    }
    Tcl_IncrRefCount(chain);
    {
	Tcl_Obj *tx = TclTypeSHTreeText(interp, chain, 0);

	if (tx != NULL) {
	    Tcl_IncrRefCount(tx);
	    text = Tcl_ObjPrintf("(%s)", Tcl_GetString(tx));
	    Tcl_DecrRefCount(tx);
	}
    }
    Tcl_DecrRefCount(chain);
    if (text == NULL) {
	goto fail;
    }
    Tcl_DecrRefCount(parts);
    Tcl_DecrRefCount(t);
    *nfp = nf;
    return text;

  fail:
    for (j = 0; j < nf; j++) {
	Tcl_DecrRefCount(fvar[j]);
    }
    *nfp = 0;
    Tcl_DecrRefCount(parts);
    Tcl_DecrRefCount(t);
    return NULL;
}

/* le corps d'un foreach : ses plis réécrits, puis son graphe */
static VecGraph *
VecGraphParseFold(Tcl_Interp *interp, const char *s, const char *e)
{
    Tcl_Obj *fvar[VG_MAXV], *text;
    int fop[VG_MAXV], ffirst[VG_MAXV], nf = 0, k;
    VecGraph *g;
    Tcl_Size tl;
    const char *t;

    if (s == e || *s != '(') {
	return NULL;
    }
    text = VGFoldRewrite(interp, s, e - s, &nf, fvar, fop, ffirst);
    if (text == NULL) {
	return NULL;
    }
    Tcl_IncrRefCount(text);
    t = Tcl_GetStringFromObj(text, &tl);
    g = VecGraphBuild(interp, t, t + tl, 2);
    Tcl_DecrRefCount(text);
    if (g == NULL) {
	for (k = 0; k < nf; k++) {
	    Tcl_DecrRefCount(fvar[k]);
	}
	return NULL;
    }
    g->isFold = 1;
    g->nfold = nf;
    for (k = 0; k < nf; k++) {
	g->fvar[k] = fvar[k];
	g->fop[k] = fop[k];
	g->ffirst[k] = ffirst[k];
    }
    /* un état n'est ni lu ni affecté ailleurs ; min et max : E neuf
     * (min rend un opérande tel quel : l'état reçoit E) */
    for (k = 0; k < nf; k++) {
	int j;

	for (j = 0; j < g->nref; j++) {
	    if (strcmp(Tcl_GetString(g->ref[j]), Tcl_GetString(fvar[k]))
		    == 0) {
		goto bad;
	    }
	}
	for (j = 0; j < g->nasg; j++) {
	    if (strcmp(Tcl_GetString(g->asg[j]), Tcl_GetString(fvar[k]))
		    == 0) {
		goto bad;
	    }
	}
	if (fop[k] == VG_FOLD_MIN || fop[k] == VG_FOLD_MAX) {
	    char nm[24];

	    snprintf(nm, sizeof(nm), "VGf%d", k);
	    for (j = 0; j < g->sh->nstmt; j++) {
		const SHNode *pn = &g->sh->node[g->sh->stmtPat[j]];

		if (pn->op == SH_PNAME
			&& strcmp(Tcl_GetString(pn->name), nm) == 0) {
		    break;
		}
	    }
	    if (j == g->sh->nstmt
		    || !VecGraphFresh(g->sh, g->sh->stmtVal[j], 0)) {
		goto bad;
	    }
	}
    }
    return g;

  bad:
    TclTypeVecGraphFreeAny(g);
    return NULL;
}

static VecGraph *VecGraphBuild(Tcl_Interp *interp, const char *s,
	const char *e, int mode);

/*
 * v18n : la forme du corps. Une boucle imbriquée, lmap w1 $M1 ?w2 $M2 ...?
 * {corps} (une seule commande, les listes des variables simples) : le
 * graphe est celui du corps intérieur, et chaque voie est une paire
 * (élément extérieur, élément intérieur) ; les listes intérieures sont
 * lues une fois (elles ne doivent pas dépendre de la boucle extérieure).
 */
static VecGraph *VecGraphParseFold(Tcl_Interp *interp, const char *s,
	const char *e);

static VecGraph *
VecGraphParse(Tcl_Interp *interp, Tcl_Obj *bodyObj, int isLmap)
{
    Tcl_Size len;
    const char *s = Tcl_GetStringFromObj(bodyObj, &len), *e = s + len;
    Tcl_Parse parse;
    Tcl_Token *w;
    Tcl_Obj *iv[VG_MAXV], *il[VG_MAXV];
    VecGraph *g = NULL;
    const char *bs = NULL, *be = NULL, *end;
    int k, ni = 0, ok;

    while (s < e && isspace(UCHAR(*s))) {
	s++;
    }
    while (e > s && isspace(UCHAR(e[-1]))) {
	e--;
    }
    if (!isLmap) {
	return VecGraphParseFold(interp, s, e);
    }
    if (e - s < 5 || strncmp(s, "lmap", 4) != 0 || !isspace(UCHAR(s[4]))) {
	return VecGraphBuild(interp, s, e, 0);
    }
    if (Tcl_ParseCommand(NULL, s, e - s, 0, &parse) != TCL_OK) {
	return NULL;
    }
    end = parse.commandStart + parse.commandSize;
    ok = parse.numWords >= 4 && (parse.numWords % 2) == 0
	    && parse.numWords - 2 <= 2 * VG_MAXV && parse.commentSize == 0
	    && TclParseAllWhiteSpace(end, e - end) == e - end
	    && parse.tokenPtr->type == TCL_TOKEN_SIMPLE_WORD;
    w = parse.tokenPtr;
    for (k = 1; ok && k < parse.numWords; k++) {
	Tcl_Token *c;

	w += w->numComponents + 1;
	c = w + 1;
	if (k == parse.numWords - 1) {
	    /* le corps intérieur : entre accolades */
	    ok = w->type == TCL_TOKEN_SIMPLE_WORD && w->start[0] == '{';
	    bs = c->start;
	    be = c->start + c->size;
	} else if (k % 2 == 1) {
	    /* une variable : un nom simple */
	    ok = w->type == TCL_TOKEN_SIMPLE_WORD && c->size > 0
		    && TclTypeMName(c->start, c->size);
	    if (ok) {
		iv[ni] = Tcl_NewStringObj(c->start, c->size);
	    }
	} else {
	    /* sa liste : $nom */
	    ok = w->type == TCL_TOKEN_WORD && w->numComponents == 2
		    && c->type == TCL_TOKEN_VARIABLE && c->numComponents == 1
		    && c[1].type == TCL_TOKEN_TEXT
		    && TclTypeMName(c[1].start, c[1].size);
	    if (ok) {
		il[ni] = Tcl_NewStringObj(c[1].start, c[1].size);
		ni++;
	    } else {
		Tcl_DecrRefCount(Tcl_NewListObj(1, &iv[ni]));
	    }
	}
    }
    Tcl_FreeParse(&parse);
    if (ok) {
	g = VecGraphBuild(interp, bs, be, 1);
    }
    if (g != NULL) {
	for (k = 0; k < ni; k++) {
	    g->inVar[k] = iv[k];
	    g->inList[k] = il[k];
	    Tcl_IncrRefCount(iv[k]);
	    Tcl_IncrRefCount(il[k]);
	}
	g->nin = ni;
	/* une variable intérieure affectée par le corps : non */
	for (k = 0; k < g->nasg && ok; k++) {
	    int j;

	    for (j = 0; j < ni; j++) {
		if (strcmp(Tcl_GetString(g->asg[k]),
			Tcl_GetString(iv[j])) == 0) {
		    ok = 0;
		}
	    }
	}
	if (!ok) {
	    TclTypeVecGraphFreeAny(g);
	    g = NULL;
	}
    } else {
	for (k = 0; k < ni; k++) {
	    Tcl_DecrRefCount(Tcl_NewListObj(1, &iv[k]));
	    Tcl_DecrRefCount(Tcl_NewListObj(1, &il[k]));
	}
    }
    return g;
}

static VecGraph *
VecGraphBuild(Tcl_Interp *interp, const char *s, const char *e, int mode)
{
    Tcl_Obj *text;
    SLShape *sh;
    VecGraph *g;
    int k, calls = 0;

    while (s < e && isspace(UCHAR(*s))) {
	s++;
    }
    while (e > s && isspace(UCHAR(e[-1]))) {
	e--;
    }
    if (s == e) {
	return NULL;
    }
    if (*s == '(') {
	text = Tcl_NewStringObj(s, e - s);
    } else {
	/* une seule commande : ([commande]) */
	Tcl_Parse parse;
	const char *end;

	if (Tcl_ParseCommand(NULL, s, e - s, 0, &parse) != TCL_OK) {
	    return NULL;
	}
	end = parse.commandStart + parse.commandSize;
	k = (parse.numWords >= 1 && parse.commentSize == 0
		&& TclParseAllWhiteSpace(end, e - end) == e - end);
	Tcl_FreeParse(&parse);
	if (!k || memchr(s, ';', (size_t) (e - s)) != NULL
		|| memchr(s, '\n', (size_t) (e - s)) != NULL) {
	    return NULL;
	}
	text = Tcl_ObjPrintf("([%.*s])", (int) (e - s), s);
    }
    Tcl_IncrRefCount(text);
    {
	Tcl_Size tl;
	const char *t = Tcl_GetStringFromObj(text, &tl);

	sh = SHBuild(interp, t, tl);
    }
    if (!sh->ok) {
	SHRelease(sh);
	Tcl_DecrRefCount(text);
	return NULL;
    }
    g = (VecGraph *) Tcl_Alloc(sizeof(VecGraph));
    memset(g, 0, sizeof(VecGraph));
    g->sh = sh;
    g->body = text;
    /* v18n : les instructions. Les noms affectés sont écrits après la
     * boucle ; aucun ne doit être lu avant d'être affecté (par sa propre
     * instruction ou une précédente) : ce serait un pli, l'état d'un tour
     * lu au suivant */
    if (sh->nstmt > 0) {
	Tcl_Obj *all = Tcl_NewObj(), *later, **ev;
	Tcl_Size ne, q;
	int bad = 0;

	Tcl_IncrRefCount(all);
	for (k = 0; k < sh->nstmt && !bad; k++) {
	    bad = !VecGraphNames(sh, sh->stmtPat[k], SH_PNAME, all, 0);
	}
	for (k = 0; k < sh->nstmt && !bad; k++) {
	    Tcl_Obj *refs = Tcl_NewObj();
	    int j;

	    Tcl_IncrRefCount(refs);
	    later = Tcl_NewObj();
	    Tcl_IncrRefCount(later);
	    for (j = k; j < sh->nstmt && !bad; j++) {
		bad = !VecGraphNames(sh, sh->stmtPat[j], SH_PNAME, later, 0);
	    }
	    bad = bad || !VecGraphNames(sh, sh->stmtVal[k], SH_REF, refs, 0);
	    Tcl_ListObjGetElements(NULL, refs, &ne, &ev);
	    for (q = 0; q < ne && !bad; q++) {
		bad = VecGraphIn(later, ev[q]);
	    }
	    Tcl_DecrRefCount(refs);
	    Tcl_DecrRefCount(later);
	}
	Tcl_ListObjGetElements(NULL, all, &ne, &ev);
	if (ne > VG_MAXV) {
	    bad = 1;
	}
	for (q = 0; q < ne && !bad; q++) {
	    g->asg[g->nasg] = ev[q];
	    Tcl_IncrRefCount(ev[q]);
	    g->nasg++;
	}
	Tcl_DecrRefCount(all);
	if (bad) {
	    TclTypeVecGraphFreeAny(g);
	    return NULL;
	}
    }
    for (k = 0; k < sh->nnode; k++) {
	const SHNode *nd = &sh->node[k];
	int j;

	if (nd->op == SH_CALL) {
	    calls++;
	}
	if (nd->op != SH_REF) {
	    continue;
	}
	for (j = 0; j < g->nasg; j++) {
	    if (strcmp(Tcl_GetString(g->asg[j]), Tcl_GetString(nd->name))
		    == 0) {
		break;
	    }
	}
	if (j < g->nasg) {
	    continue;			/* (un nom affecté : une valeur du
					 * graphe) */
	}
	for (j = 0; j < g->nref; j++) {
	    if (strcmp(Tcl_GetString(g->ref[j]), Tcl_GetString(nd->name))
		    == 0) {
		break;
	    }
	}
	if (j < g->nref) {
	    continue;
	}
	if (g->nref == VG_MAXV) {
	    calls = 0;
	    break;
	}
	g->ref[g->nref] = nd->name;
	Tcl_IncrRefCount(nd->name);
	g->nref++;
    }
    if (calls == 0 && mode != 1) {
	TclTypeVecGraphFreeAny(g);
	return NULL;
    }
    if (mode == 2) {
	return g;			/* (foreach : le résultat, les E) */
    }
    {
	int res = sh->result;

	/* ( s = E; $s ) : le résultat est la valeur de E */
	for (k = sh->nstmt - 1; k >= 0 && sh->node[res].op == SH_REF
		&& sh->node[res].path == NULL; k--) {
	    const SHNode *pn = &sh->node[sh->stmtPat[k]];

	    if (pn->op == SH_PNAME && strcmp(Tcl_GetString(pn->name),
		    Tcl_GetString(sh->node[res].name)) == 0) {
		res = sh->stmtVal[k];
		break;
	    }
	}
	if (sh->node[res].op == SH_CALL) {
	    g->retCmd = sh->node[res].name;
	    Tcl_IncrRefCount(g->retCmd);
	} else if (!VecGraphFresh(sh, res, 0)) {
	    TclTypeVecGraphFreeAny(g);		/* un opérande rendu tel quel */
	    return NULL;
	}
    }
    return g;
}

/*
 * Une variable que la voie graphe écrit après la boucle. Comme la boucle
 * ordinaire : ni trace, ni tableau, ni contrat posé par une déclaration.
 * Une variable typée par adoption (VAR_TYPED : elle tient une valeur
 * typée) est admise : une variable de boucle si le dernier élément est une
 * valeur typée réglée (foreach remplace alors le type, sans contrôle), un
 * nom affecté si son type n'a ni prédicat ni représentation (chaque tour y
 * écrit une valeur du même type que le dernier : s'il passe, tous
 * passent).
 */
static int
VecGraphVarOk(Tcl_Interp *interp, Tcl_Obj *name, int isLoop, Tcl_Obj *last)
{
    Var *varPtr, *arrayPtr = NULL;
    const char *n = Tcl_GetString(name);

    if (strchr(n, '(') != NULL || *n == '\0') {
	return 0;
    }
    varPtr = TclObjLookupVarEx(interp, name, NULL, 0, NULL, 0, 0, &arrayPtr);
    if (varPtr == NULL) {
	return 1;			/* (pas encore là : créée sans trace) */
    }
    if (TclIsVarArray(varPtr) || TclIsVarTraced(varPtr)
	    || (arrayPtr != NULL && TclIsVarTraced(arrayPtr))
	    || (varPtr->flags & VAR_CONTRACT)) {
	return 0;
    }
    if (!(varPtr->flags & VAR_TYPED)) {
	return 1;
    }
    if (isLoop) {
	return last != NULL && TclIsAnnotated(last)
		&& TclAnnotIsSettled(last);
    }
    {
	Tcl_Obj *v = varPtr->value.objPtr;
	TclType *vt = NULL;

	return v != NULL && TclIsAnnotated(v) && TclAnnotIsSettled(v)
		&& TclAnnotInfo(v, NULL, &vt, NULL, NULL) == 1 && vt != NULL
		&& vt->pred == NULL && vt->binLink == NULL
		&& SLAllPlain(vt, 0);
    }
}

/* la variable de boucle reçoit son dernier élément, comme foreach : une
 * variable typée par adoption prend le type de l'élément */
static Tcl_Obj *
VecGraphSetLoop(Tcl_Interp *interp, Tcl_Obj *name, Tcl_Obj *last)
{
    Var *varPtr, *arrayPtr = NULL;

    varPtr = TclObjLookupVarEx(interp, name, NULL, 0, NULL, 0, 0, &arrayPtr);
    if (varPtr != NULL && (varPtr->flags & VAR_TYPED)
	    && !(varPtr->flags & VAR_CONTRACT) && TclIsAnnotated(last)
	    && TclAnnotIsSettled(last)) {
	varPtr->flags &= ~VAR_TYPED;	/* (remplacée par un élément typé) */
    }
    return Tcl_ObjSetVar2(interp, name, NULL, last, TCL_LEAVE_ERR_MSG);
}

/* le texte du type de la valeur o pour un champ : le type d'une valeur
 * typée réglée, double pour un flottant nu ; NULL sinon */
static Tcl_Obj *
VecGraphTypeOf(Tcl_Interp *interp, Tcl_Obj *o)
{
    TclType *vt = NULL;
    MNum m;

    if (TclIsAnnotated(o)) {
	if (TclAnnotIsSettled(o) && TclAnnotInfo(o, NULL, &vt, NULL, NULL) == 1
		&& vt != NULL) {
	    Tcl_Obj *t = Tcl_NewStringObj(vt->name, -1);	/* (son nom : le
							 * même type) */

	    Tcl_IncrRefCount(t);
	    return t;
	}
	return NULL;
    }
    (void) interp;
    if (TclTypeMNumOf(o, &m) && m.isD == 1) {
	Tcl_Obj *t = Tcl_NewStringObj("double", 6);

	Tcl_IncrRefCount(t);
	return t;
    }
    return NULL;
}

/* (pour la compilation : un graphe, et chacun de ses appels une procédure
 * typée maintenant) */
int
TclTypeVecGraphForm(Tcl_Interp *interp, const char *body, Tcl_Size len,
	int isLmap)
{
    Tcl_Obj *b;
    VecGraph *g;
    int ok = 0, k;

    if (TclTypeVecEnv(VEC_ENV_NOGRAPH)) {
	return 0;
    }
    b = Tcl_NewStringObj(body, len);
    Tcl_IncrRefCount(b);
    g = VecGraphParse(interp, b, isLmap);
    Tcl_DecrRefCount(b);
    if (g == NULL) {
	return 0;
    }
    ok = 1;				/* (VecGraphParse : au moins un appel,
					 * sauf une boucle imbriquée) */
    for (k = 0; k < g->sh->nnode; k++) {
	const SHNode *nd = &g->sh->node[k];
	Tcl_Command cmd;
	Proc *proc;

	if (nd->op != SH_CALL) {
	    continue;
	}
	cmd = Tcl_FindCommand(interp, Tcl_GetString(nd->name), NULL, 0);
	ok = cmd != NULL && (proc = TclIsProc((Command *) cmd)) != NULL
		&& proc->typedSig != NULL;
	if (!ok) {
	    break;
	}
    }
    TclTypeVecGraphFreeAny(g);
    return ok;
}

int
TclTypeVecGraphLoop(Tcl_Interp *interp, int isLmap, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    Interp *iPtr = (Interp *) interp;
    VecSlot *sl;
    VecGraph *g = NULL;
    Tcl_Obj *names[2 * VG_MAXV], **lev[2 * VG_MAXV], *inv[VG_MAXV];
    Tcl_Obj *ttx[VG_MAXV], *res = NULL, *key = NULL, *cur = NULL;
    Tcl_Size nloop, nall, n = -1, m = 1, N, i, k;
    int ldim[2 * VG_MAXV];		/* 0 : boucle extérieure ; 1 :
					 * intérieure (v18n) */
    int isLoop[VG_MAXV], loopOf[VG_MAXV], rc = TCL_CONTINUE, l, nl, *flatOff
	    = NULL, fsize[VG_MAXV];
    TclType *ctp[VG_MAXV];
    TclTypedSig *sig;
    SLProg *p;
    size_t uid, gen = 0;
    double *in = NULL, *val = NULL, out[64], *fbuf[VG_MAXV];
    double *invIn = NULL;		/* v18n : les entrées fixes, lues une
					 * fois */
    unsigned char *fok[VG_MAXV];	/* (mise à plat réussie, par élément) */
    /* v18n : les plis d'un foreach : l'état, celui d'avant le dernier
     * tour, la source d'un min/max (-1 : la valeur d'origine) */
    Tcl_Obj *forig[VG_MAXV];
    double fcur[VG_MAXV], fprev[VG_MAXV];
    Tcl_Size fwin[VG_MAXV], fprevWin[VG_MAXV];
    int nfo = 0;

    memset(names, 0, sizeof(names));
    memset(ttx, 0, sizeof(ttx));
    memset(fbuf, 0, sizeof(fbuf));
    memset(fok, 0, sizeof(fok));
    memset(forig, 0, sizeof(forig));
    if (objc < 4 || (objc % 2) != 0
	    || TclTypeOpsMode() == TCL_TYPE_OPS_OFF
	    || TclTypeVecEnv(VEC_ENV_NOVECLOOP) || TclTypeVecEnv(VEC_ENV_NOSTRAIGHT)
	    || TclTypeVecEnv(VEC_ENV_NOGRAPH)
	    || iPtr->tracePtr != NULL || iPtr->tracesForbiddingInline > 0) {
	return TCL_CONTINUE;
    }
    nloop = (objc - 2) / 2;
    if (nloop > VG_MAXV) {
	return TCL_CONTINUE;
    }
    sl = TclTypeVecSlotOf(interp, objv[objc - 1]);
    if (sl == NULL) {
	return TCL_CONTINUE;
    }
    if (sl->graph == NULL) {
	sl->graph = VecGraphParse(interp, objv[objc - 1], isLmap);
	if (sl->graph == NULL) {
	    sl->graph = INT2PTR(1);	/* (pas un graphe : connu) */
	}
    }
    if (sl->graph == INT2PTR(1)) {
	return TCL_CONTINUE;
    }
    g = (VecGraph *) sl->graph;
    if (g->isFold == isLmap) {
	return TCL_CONTINUE;		/* (un corps lu pour l'autre boucle) */
    }
    g->refs++;
    /* les variables de boucle (un nom chacune, copié : la liste des noms
     * change de forme quand le nom sert à chercher la variable) */
    for (k = 0; k < nloop; k++) {
	Tcl_Obj **vv;
	Tcl_Size nv, ml;
	const char *vn;

	if (Tcl_ListObjGetElements(NULL, objv[1 + 2 * k], &nv, &vv) != TCL_OK
		|| nv != 1) {
	    goto done;
	}
	vn = Tcl_GetString(vv[0]);
	if (strpbrk(vn, "{}()") != NULL || strstr(vn, "::") != NULL
		|| strcmp(vn, "args") == 0) {
	    goto done;
	}
	names[k] = Tcl_NewStringObj(vn, -1);
	Tcl_IncrRefCount(names[k]);
	ldim[k] = 0;
	if (Tcl_ListObjGetElements(NULL, objv[2 + 2 * k], &ml, &lev[k])
		!= TCL_OK || (n >= 0 && ml != n) || ml == 0
		|| !VecGraphVarOk(interp, names[k], 1, lev[k][ml - 1])) {
	    goto done;
	}
	n = ml;
    }
    m = 1;
    nall = nloop;
    /* v18n : une boucle intérieure ; ses listes, lues une fois, ne sont ni
     * des variables de boucle ni des noms affectés */
    for (k = 0; k < g->nin; k++) {
	Tcl_Obj *lv, **ev;
	Tcl_Size j, ne;
	Var *varPtr, *arrayPtr = NULL;

	for (j = 0; j < nall; j++) {
	    if (strcmp(Tcl_GetString(names[j]), Tcl_GetString(g->inVar[k]))
		    == 0 || strcmp(Tcl_GetString(names[j]),
		    Tcl_GetString(g->inList[k])) == 0) {
		goto done;
	    }
	}
	for (j = 0; j < g->nin; j++) {
	    if (strcmp(Tcl_GetString(g->inVar[j]),
		    Tcl_GetString(g->inList[k])) == 0) {
		goto done;
	    }
	}
	for (j = 0; j < g->nasg; j++) {
	    if (strcmp(Tcl_GetString(g->asg[j]),
		    Tcl_GetString(g->inList[k])) == 0) {
		goto done;
	    }
	}
	varPtr = TclObjLookupVarEx(interp, g->inList[k], NULL, 0, NULL, 0,
		0, &arrayPtr);
	if (varPtr == NULL || TclIsVarArray(varPtr) || TclIsVarTraced(varPtr)
		|| (arrayPtr != NULL && TclIsVarTraced(arrayPtr))
		|| (lv = Tcl_ObjGetVar2(interp, g->inList[k], NULL, 0)) == NULL
		|| Tcl_ListObjGetElements(NULL, lv, &ne, &ev) != TCL_OK
		|| ne == 0 || (k > 0 && ne != m)) {
	    Tcl_ResetResult(interp);
	    goto done;
	}
	m = ne;
	names[nall] = g->inVar[k];
	Tcl_IncrRefCount(names[nall]);
	lev[nall] = ev;
	ldim[nall] = 1;
	if (!VecGraphVarOk(interp, names[nall], 1, ev[ne - 1])) {
	    nall++;
	    goto done;
	}
	nall++;
    }
    N = n * m;
    if (N < VPC_MIN) {
	goto done;
    }
    /* v18n : les états des plis : là, des nombres, sans trace ni contrat,
     * pas des variables de boucle */
    for (k = 0; k < g->nfold; k++) {
	Tcl_Obj *o;
	MNum mn;
	Tcl_Size j;

	for (j = 0; j < nall; j++) {
	    if (strcmp(Tcl_GetString(names[j]), Tcl_GetString(g->fvar[k]))
		    == 0) {
		goto done;
	    }
	}
	if (!VecGraphVarOk(interp, g->fvar[k], 0, NULL)
		|| (o = Tcl_ObjGetVar2(interp, g->fvar[k], NULL, 0)) == NULL) {
	    Tcl_ResetResult(interp);
	    goto done;
	}
	if (!TclTypeMNumOf(TCL_ANNOT_CONTENT(o), &mn)) {
	    goto done;
	}
	if (mn.isD) {
	    fcur[k] = mn.d;
	} else if (mn.w > ((Tcl_WideInt) 1 << 53)
		|| mn.w < -((Tcl_WideInt) 1 << 53)) {
	    goto done;			/* (un entier que le double change) */
	} else {
	    fcur[k] = (double) mn.w;
	}
	if (!isfinite(fcur[k])) {
	    goto done;
	}
	forig[k] = o;
	Tcl_IncrRefCount(o);
	fwin[k] = -1;
	nfo = k + 1;
    }
    /* les noms affectés : ni variable de boucle, ni trace, ni type, ni
     * contrat (chaque écriture de la boucle ordinaire les verrait) */
    for (k = 0; k < g->nasg; k++) {
	Tcl_Size j;

	for (j = 0; j < nall; j++) {
	    if (strcmp(Tcl_GetString(g->asg[k]), Tcl_GetString(names[j]))
		    == 0) {
		goto done;
	    }
	}
	if (strstr(Tcl_GetString(g->asg[k]), "::") != NULL
		|| !VecGraphVarOk(interp, g->asg[k], 0, NULL)) {
	    goto done;
	}
    }
    /* chaque nom lu : une variable de boucle, ou une valeur lue une fois ;
     * son type */
    key = Tcl_NewObj();
    Tcl_IncrRefCount(key);
    for (k = 0; k < g->nref; k++) {
	const char *rn = Tcl_GetString(g->ref[k]);
	Tcl_Size j;

	loopOf[k] = -1;
	for (j = 0; j < nall; j++) {
	    if (strcmp(rn, Tcl_GetString(names[j])) == 0) {
		loopOf[k] = (int) j;
	    }
	}
	isLoop[k] = (loopOf[k] >= 0);
	if (strcmp(rn, "args") == 0 || strstr(rn, "::") != NULL) {
	    goto done;
	}
	if (isLoop[k]) {
	    inv[k] = NULL;
	    ttx[k] = VecGraphTypeOf(interp, lev[loopOf[k]][0]);
	} else {
	    Var *varPtr, *arrayPtr = NULL;

	    varPtr = TclObjLookupVarEx(interp, g->ref[k], NULL, 0, NULL, 0,
		    0, &arrayPtr);
	    if (varPtr == NULL || TclIsVarArray(varPtr)
		    || TclIsVarTraced(varPtr)
		    || (arrayPtr != NULL && TclIsVarTraced(arrayPtr))) {
		goto done;
	    }
	    inv[k] = Tcl_ObjGetVar2(interp, g->ref[k], NULL, 0);
	    if (inv[k] == NULL) {
		Tcl_ResetResult(interp);
		goto done;
	    }
	    ttx[k] = VecGraphTypeOf(interp, inv[k]);
	}
	if (ttx[k] == NULL) {
	    goto done;
	}
	Tcl_AppendPrintfToObj(key, "{%s}%s ", Tcl_GetString(ttx[k]), rn);
    }
    (void) TclTypesGeneration(interp, &uid, &gen);
    /* le retour */
    if (g->isFold) {
	if (g->nfold == 1) {
	    Tcl_AppendToObj(key, "-> double", -1);
	} else {
	    Tcl_AppendPrintfToObj(key, "-> list(%d).double", g->nfold);
	}
    } else if (g->retCmd != NULL) {
	Tcl_Command cmd = Tcl_GetCommandFromObj(interp, g->retCmd);
	Proc *cproc;
	TclTypedSig *csig;

	if (cmd == NULL || TclGetOriginalCommand(cmd) != NULL
		|| (cproc = TclIsProc((Command *) cmd)) == NULL
		|| (csig = (TclTypedSig *) cproc->typedSig) == NULL
		|| csig->retText == NULL || csig->unfold != 0) {
	    goto done;
	}
	Tcl_AppendPrintfToObj(key, "-> %s", Tcl_GetString(csig->retText));
    } else {
	Tcl_AppendToObj(key, "-> double", -1);
    }
    /* le programme : celui de la même clé, à jour, ou refait */
    if (g->p == NULL || g->gen != gen || strcmp(Tcl_GetString(g->key),
	    Tcl_GetString(key)) != 0 || (g->p->ndep > 0
	    && !SLDepsOk(interp, g->p))) {
	Tcl_Obj *argl = Tcl_NewObj(), *nm;	/* {T}a; {T}b */
	void *sv = NULL;
	int typedArgs = 0, ok;
	const char *kt = Tcl_GetString(key), *arrow = strstr(kt, "-> ");

	VecGraphDrop(g);
	for (k = 0; k < g->nref; k++) {
	    Tcl_AppendPrintfToObj(argl, "%s{%s}%s", k ? "; " : "",
		    Tcl_GetString(ttx[k]), Tcl_GetString(g->ref[k]));
	}
	nm = Tcl_ObjPrintf("{%s}lmap", arrow + 3);
	Tcl_IncrRefCount(argl);
	Tcl_IncrRefCount(nm);
	ok = TclTypedProcSigNs(interp, Tcl_GetCurrentNamespace(interp), nm,
		argl, &sv, &typedArgs) == TCL_OK && sv != NULL;
	if (!ok) {
	    Tcl_ResetResult(interp);
	    if (sv != NULL) {
		TclTypedSigRelease(sv);
	    }
	    Tcl_DecrRefCount(argl);
	    Tcl_DecrRefCount(nm);
	    goto done;
	}
	Tcl_DecrRefCount(argl);
	Tcl_DecrRefCount(nm);
	sig = (TclTypedSig *) sv;
	/* le retour (le nom n'est pas une valeur notée : posé ici) */
	TclTypeDecrIf(sig->retText);
	sig->retText = Tcl_NewStringObj(arrow + 3, -1);
	Tcl_IncrRefCount(sig->retText);
	sig->unfold = 0;
	sig->retTp = NULL;
	if (sig->n != g->nref || sig->npos != sig->n || sig->nopts > 0
		|| sig->rest || sig->vpos >= 0) {
	    TclTypedSigRelease(sig);
	    goto done;
	}
	sig->slBusy = 1;
	p = SLCompileEx(interp, sig, g->body, gen,
		Tcl_GetCurrentNamespace(interp), 0, g->sh);
	sig->slBusy = 0;
	g->sig = sig;
	g->p = p;
	g->gen = gen;
	g->key = key;
	Tcl_IncrRefCount(key);
    }
    sig = g->sig;
    p = g->p;
    if (p == NULL || !p->ok || p->nleaf > 64
	    || (g->isFold && p->nleaf != g->nfold)) {
	goto done;
    }
    for (k = 0; k < p->ndep; k++) {
	if (p->dep[k].cmd != NULL && p->dep[k].cmd->tracePtr != NULL) {
	    goto done;
	}
    }
    /* chaque élément, chaque valeur lue, tels quels dans leurs champs (les
     * champs sont dans l'ordre des noms lus) */
    for (k = 0; k < g->nref; k++) {
	TypedArg *a = &sig->a[sig->pos[k]];

	if (isLoop[k]) {
	    Tcl_Obj **ev = lev[loopOf[k]];
	    Tcl_Size cnt = ldim[loopOf[k]] ? m : n;

	    for (i = 0; i < cnt; i++) {
		if (!SLWordCheck(interp, a, ev[i], gen)) {
		    goto done;
		}
	    }
	} else if (!SLWordCheck(interp, a, inv[k], gen)) {
	    goto done;
	}
    }
    /* les champs en objets d'une variable de boucle, lus à plat */
    flatOff = (int *) Tcl_Alloc(((size_t) p->nin + 1) * sizeof(int));
    for (k = 0; k < g->nref; k++) {
	ctp[k] = isLoop[k] ? sig->a[sig->pos[k]].ctp : NULL;
	fsize[k] = (ctp[k] != NULL && ctp[k]->kind != TCLT_DOUBLE)
		? SLFlatSize(ctp[k], 0) : -1;
	if (fsize[k] > 0) {
	    /* une mise à plat par élément distinct : la boucle intérieure,
	     * ses m éléments une fois ; l'extérieure, ses éléments d'un
	     * bloc (au plus VPC_LANES) */
	    size_t ne = (ldim[loopOf[k]] && m > VPC_LANES) ? (size_t) m
		    : VPC_LANES;

	    fbuf[k] = (double *) Tcl_Alloc((size_t) fsize[k] * ne
		    * sizeof(double));
	    fok[k] = (unsigned char *) Tcl_Alloc(ne);
	    if (ldim[loopOf[k]]) {
		Tcl_Size e;

		for (e = 0; e < m; e++) {
		    int pos = 0;

		    fok[k][e] = (unsigned char) SLFlatten(ctp[k],
			    lev[loopOf[k]][e], fbuf[k] + (size_t) e
			    * fsize[k], &pos, 0);
		}
	    }
	}
    }
    for (k = 0; k < p->nin; k++) {
	const SLInput *ip = &p->in[k];
	Tcl_Size j = SLPosOf(sig, ip->arg);
	int off;

	flatOff[k] = -1;
	if (j < 0) {
	    goto done;
	}
	if (isLoop[j] && fbuf[j] != NULL && ip->path != NULL
		&& SLTypeAt(ctp[j], ip->path, (Tcl_Size) strlen(ip->path),
		    &off) != NULL && off < fsize[j]) {
	    flatOff[k] = off;
	}
    }
    in = (double *) Tcl_Alloc(((size_t) p->nin + 1) * VPC_LANES
	    * sizeof(double));
    invIn = (double *) Tcl_Alloc(((size_t) p->nin + 1) * sizeof(double));
    for (k = 0; k < p->nin; k++) {
	Tcl_Size j = SLPosOf(sig, p->in[k].arg);

	if (!isLoop[j] && !SLReadInput(&p->in[k], inv[j], &invIn[k])) {
	    goto done;
	}
    }
    val = (double *) Tcl_Alloc(((size_t) p->nnode + 1) * VPC_LANES
	    * sizeof(double));
    res = Tcl_NewListObj(n, NULL);
    Tcl_IncrRefCount(res);
#define VG_IDX(j_, L_) (ldim[j_] ? (L_) % m : (L_) / m)
    for (i = 0; i < N; i += nl) {
	Tcl_Size o0 = i / m;		/* (le premier élément extérieur du
					 * bloc) */

	nl = (int) ((N - i < VPC_LANES) ? N - i : VPC_LANES);
	for (k = 0; k < g->nref; k++) {
	    Tcl_Size e, o1;

	    if (fbuf[k] == NULL || ldim[loopOf[k]]) {
		continue;
	    }
	    o1 = (i + nl - 1) / m;
	    for (e = o0; e <= o1; e++) {
		int pos = 0;

		fok[k][e - o0] = (unsigned char) SLFlatten(ctp[k],
			lev[loopOf[k]][e], fbuf[k] + (size_t) (e - o0)
			* fsize[k], &pos, 0);
	    }
	}
	for (k = 0; k < p->nin; k++) {
	    const SLInput *ip = &p->in[k];
	    Tcl_Size j = SLPosOf(sig, ip->arg);
	    double *dst = in + (size_t) k * VPC_LANES;

	    if (!isLoop[j]) {
		for (l = 0; l < nl; l++) {
		    dst[l] = invIn[k];	/* (lue une fois) */
		}
		continue;
	    }
	    for (l = 0; l < nl; l++) {
		Tcl_Size ei = VG_IDX(loopOf[j], i + l);
		Tcl_Size slot = ldim[loopOf[j]] ? ei : ei - o0;

		if (flatOff[k] >= 0 && fok[j][slot]) {
		    dst[l] = fbuf[j][(size_t) slot * fsize[j] + flatOff[k]];
		} else if (!SLReadInput(ip, lev[loopOf[j]][ei], dst + l)) {
		    goto done;
		}
	    }
	}
	if (!SLNodesRunN(p, in, val, nl)) {
	    goto done;
	}
	for (l = 0; l < nl; l++) {
	    Tcl_Obj *r;

	    for (k = 0; k < p->nleaf; k++) {
		out[k] = val[(size_t) p->leaf[k].root * VPC_LANES + l];
	    }
	    if (g->isFold) {
		/* les plis, dans l'ordre des éléments */
		for (k = 0; k < g->nfold; k++) {
		    double e = out[k], c = fcur[k];

		    if (i + l == N - 1) {
			fprev[k] = c;
			fprevWin[k] = fwin[k];
		    }
		    switch (g->fop[k]) {
		    case VG_FOLD_ADD:
			c = g->ffirst[k] ? c + e : e + c;
			fwin[k] = i + l;
			break;
		    case VG_FOLD_MUL:
			c = g->ffirst[k] ? c * e : e * c;
			fwin[k] = i + l;
			break;
		    case VG_FOLD_MIN:	/* (le premier gagne à égalité) */
			if (g->ffirst[k] ? (e < c) : !(c < e)) {
			    c = e;
			    fwin[k] = i + l;
			}
			break;
		    default:
			if (g->ffirst[k] ? (e > c) : !(c > e)) {
			    c = e;
			    fwin[k] = i + l;
			}
			break;
		    }
		    if (!isfinite(c)) {
			goto done;
		    }
		    fcur[k] = c;
		}
		continue;
	    }
	    if (g->retCmd == NULL) {
		r = Tcl_NewDoubleObj(out[0]);	/* (comme expr) */
		Tcl_IncrRefCount(r);
	    } else if ((r = SLResultObj(interp, sig, p, out)) == NULL) {
		goto done;
	    }
	    if (g->nin == 0) {
		Tcl_ListObjAppendElement(NULL, res, r);
	    } else {
		/* la liste intérieure d'un élément extérieur */
		if (cur == NULL) {
		    cur = Tcl_NewListObj(m, NULL);
		    Tcl_IncrRefCount(cur);
		}
		Tcl_ListObjAppendElement(NULL, cur, r);
		if ((i + l) % m == m - 1) {
		    Tcl_ListObjAppendElement(NULL, res, cur);
		    Tcl_DecrRefCount(cur);
		    cur = NULL;
		}
	    }
	    Tcl_DecrRefCount(r);
	}
    }
#undef VG_IDX
    /* les variables de boucle : leur dernier élément, comme après la
     * boucle */
    for (k = 0; k < nloop; k++) {
	if (VecGraphSetLoop(interp, names[k], lev[k][n - 1]) == NULL) {
	    rc = TCL_ERROR;
	    goto done;
	}
    }
    /* v18n : les noms affectés par le corps : ceux du dernier tour. Le
     * corps (pur, ses variables sans trace) est exécuté une fois sur le
     * dernier élément, comme le dernier tour de la boucle : chaque
     * variable reçoit exactement ce qu'elle aurait reçu. Un échec (qui ne
     * devrait pas arriver) rend la main à la boucle ordinaire, qui refait
     * tout depuis le début. */
    /* v18n : les états des plis : celui d'avant le dernier tour (le corps
     * exécuté sur le dernier élément fait le dernier pas) */
    for (k = 0; k < g->nfold; k++) {
	Tcl_Obj *o = (fprevWin[k] < 0) ? forig[k]
		: Tcl_NewDoubleObj(fprev[k]);

	if (Tcl_ObjSetVar2(interp, g->fvar[k], NULL, o, 0) == NULL) {
	    Tcl_ResetResult(interp);
	    goto restore;
	}
    }
    if (g->nasg > 0 || g->nin > 0 || g->isFold) {
	Tcl_Obj *body = objv[objc - 1];
	int code;

	Tcl_IncrRefCount(body);
	code = Tcl_EvalObjEx(interp, body, 0);
	Tcl_DecrRefCount(body);
	if (code != TCL_OK) {
	    Tcl_ResetResult(interp);
	    goto restore;
	}
    }
    if (g->isFold) {
	Tcl_ResetResult(interp);	/* (foreach ne rend rien) */
    } else {
	Tcl_SetObjResult(interp, res);
    }
    rc = TCL_OK;
    goto done;

  restore:
    /* (rien n'a changé : les états reprennent leur valeur d'origine, la
     * boucle ordinaire refait tout) */
    for (k = 0; k < nfo; k++) {
	if (Tcl_ObjSetVar2(interp, g->fvar[k], NULL, forig[k], 0) == NULL) {
	    Tcl_ResetResult(interp);
	}
    }
  done:
    for (k = 0; k < VG_MAXV; k++) {
	if (forig[k] != NULL) {
	    Tcl_DecrRefCount(forig[k]);
	}
    }
    if (cur != NULL) {
	Tcl_DecrRefCount(cur);
    }
    for (k = 0; k < 2 * VG_MAXV; k++) {
	if (names[k] != NULL) {
	    Tcl_DecrRefCount(names[k]);
	}
    }
    for (k = 0; k < VG_MAXV; k++) {
	if (ttx[k] != NULL) {
	    Tcl_DecrRefCount(ttx[k]);
	}
	if (fbuf[k] != NULL) {
	    Tcl_Free(fbuf[k]);
	}
	if (fok[k] != NULL) {
	    Tcl_Free(fok[k]);
	}
    }
    if (key != NULL) {
	Tcl_DecrRefCount(key);
    }
    if (res != NULL) {
	Tcl_DecrRefCount(res);
    }
    if (in != NULL) {
	Tcl_Free(in);
    }
    if (invIn != NULL) {
	Tcl_Free(invIn);
    }
    if (val != NULL) {
	Tcl_Free(val);
    }
    if (flatOff != NULL) {
	Tcl_Free(flatOff);
    }
    if (g != NULL && --g->refs == 0 && g->dead) {
	g->dead = 0;
	TclTypeVecGraphFreeAny(g);
    }
    return rc;
}
