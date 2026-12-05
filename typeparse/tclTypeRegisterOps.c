/*
 * tclTypeRegisterOps.c --
 *
 *	Le registre des spécialisations (TclTypesRegisterOps, l'entrée des
 *	bibliothèques externes, tclTypesOps.h) et les spécialisations intégrées :
 *	lecture rapide des listes de scalaires et des listes de produits typées.
 *	TIP « Types ».
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclTypes.h"
#include "tclAnnotInt.h"
#include "tclTypesInt.h"
#include "tclCompile.h"
#include "tclTomMath.h"
#include <ctype.h>
#include <stddef.h>
#include <math.h>
#include "tclTypesLocal.h"

/*
 * 23/11 : les spécialisations intégrées (voir TclTypesRegisterOps). Elles
 * ne font que ce que fait le chemin général, sans passer par la
 * résolution : même valeur, même texte.
 */

/* list.T, T scalaire simple (int, double, string, sans règle de variante) :
 * éléments nus dans le contenu (v16s), ou en cases. */
static int
MatchScalarList(Tcl_Interp *interp, const TclType *tp, void *cd)
{
    (void) interp;
    (void) cd;
    return tp->kind == TCLT_LIST && tp->elem != NULL
	    && TclAnnotPlainScalarElem(tp->elem);
}

static Tcl_Obj *
ScalarListIndex(const TclType *tp, Tcl_Obj *v, Tcl_Size i)
{
    Tcl_Obj *e = NULL;

    if (v->typePtr == &tclCompactListType) {
	TclCompactBuf *b = COMPACT_BUF(v);

	if (i < 0 || i >= b->n || b->lay->node[0].kind == CN_PROD) {
	    return NULL;
	}
	e = TclCompactDecodeScalar(&b->lay->node[0], b->data
		+ (size_t) i * b->stride + b->lay->node[0].off);
	return TclAnnotWrapElem(e, tp->elem, -1);
    }
    if (TclIsCompact(v) || Tcl_ListObjIndex(NULL, v, i, &e) != TCL_OK
	    || e == NULL || TCL_ANNOT_P(e)) {
	return NULL;
    }
    return TclAnnotWrapElem(e, tp->elem, -1);
}

static int
ScalarListIndexDouble(const TclType *tp, Tcl_Obj *v, Tcl_Size i,
	double *outPtr)
{
    Tcl_Obj *e = NULL;

    if (tp->elem->kind != TCLT_DOUBLE && tp->elem->kind != TCLT_INT) {
	return 0;
    }
    if (v->typePtr == &tclCompactListType) {
	TclCompactBuf *b = COMPACT_BUF(v);
	int r;

	if (i < 0 || i >= b->n || b->lay->node[0].kind == CN_PROD) {
	    return 0;
	}
	e = TclCompactDecodeScalar(&b->lay->node[0], b->data
		+ (size_t) i * b->stride + b->lay->node[0].off);
	r = (Tcl_GetDoubleFromObj(NULL, e, outPtr) == TCL_OK);
	TclDiscard(e);
	return r;
    }
    if (TclIsCompact(v) || Tcl_ListObjIndex(NULL, v, i, &e) != TCL_OK
	    || e == NULL || TCL_ANNOT_P(e)) {
	return 0;
    }
    return Tcl_GetDoubleFromObj(NULL, e, outPtr) == TCL_OK;
}

static const TclTypeOps scalarListOps = {
    TCL_TYPE_OPS_VERSION, "list-scalar",
    ScalarListIndex, NULL, ScalarListIndexDouble
};

/* list.P, P un produit : le champ F de l'élément I lu dans la case. */
static int
MatchProductList(Tcl_Interp *interp, const TclType *tp, void *cd)
{
    (void) interp;
    (void) cd;
    return tp->kind == TCLT_LIST && tp->elem != NULL
	    && tp->elem->kind == TCLT_PRODUCT && tp->elem->nfields > 0;
}

static Tcl_Obj *
ProductListElemField(const TclType *tp, Tcl_Obj *v, Tcl_Size i, Tcl_Size f)
{
    TclCompactBuf *b;
    const CNode *root;
    TclType *ft;
    Tcl_Size k;
    int n;

    if (v->typePtr != &tclCompactListType || f < 0 || f >= tp->elem->nfields) {
	return NULL;
    }
    b = COMPACT_BUF(v);
    root = &b->lay->node[0];
    ft = tp->elem->fields[f].type;
    if (i < 0 || i >= b->n || root->kind != CN_PROD || root->isList
	    || root->nchild != tp->elem->nfields || ft == NULL
	    || ft->kind == TCLT_SUM) {
	return NULL;
    }
    for (n = 1, k = 0; k < f; k++) {
	n += b->lay->node[n].nsub;
    }
    return TclAnnotWrapElem(TclCompactPart(b, (size_t) i * b->stride, n), ft, -1);
}

static const TclTypeOps productListOps = {
    TCL_TYPE_OPS_VERSION, "list-product",
    NULL, ProductListElemField, NULL
};

const TclTypeSpec tclBuiltinTypeSpecs[] = {
    {TCL_TYPE_OPS_VERSION, "list-scalar", 0, MatchScalarList,
	    &scalarListOps, NULL},
    {TCL_TYPE_OPS_VERSION, "list-product", 0, MatchProductList,
	    &productListOps, NULL}
};
const int tclBuiltinTypeSpecCount =
	(int) (sizeof(tclBuiltinTypeSpecs) / sizeof(tclBuiltinTypeSpecs[0]));

/* 23/11 : une valeur typée sans note (son état n'est que la référence de
 * type). */
int
TclAnnotIsPlainTyped(Tcl_Obj *objPtr)
{
    return objPtr->typePtr == &tclAnnotatedObjType
	    && ((Tcl_Obj *) objPtr->internalRep.twoPtrValue.ptr2)->typePtr
	    == &tclTypeRefObjType;
}

/* 23/11 : une valeur typée neuve de type TP autour de C, sans
 * interpréteur (spécialisations externes) ; C déjà typé : lui-même s'il est
 * de type TP, sinon NULL. */
Tcl_Obj *
TclAnnotWrapType(Tcl_Obj *c, const TclType *tp)
{
    TclType *t = NULL;

    if (c == NULL || tp == NULL) {
	return NULL;
    }
    if (c->typePtr == &tclAnnotatedObjType) {
	return (TclAnnotInfo(c, NULL, &t, NULL, NULL) == 1 && t == tp)
		? c : NULL;
    }
    return TclAnnotWrapElem(c, (TclType *) tp, -1);
}

/* 23/11 : un scalaire simple (int, double, string sans règle), comme
 * l'élément d'une list.double laissé nu dans son contenu */
int
TclTypePlainScalar(const TclType *tp)
{
    return tp != NULL && TclAnnotPlainScalarElem(tp);
}

/* 23/11 : un élément gardé nu dans le contenu d'une liste (scalaire simple
 * ou union de nombres, v16s) */
int
TclTypeBareElem(const TclType *tp)
{
    return tp != NULL && TclAnnotBareLoopElem(tp);
}

/*
 * 23/11 : le registre des spécialisations. Une déclaration fait monter la
 * génération : chaque type refait son choix à son prochain usage (les types
 * déjà définis profitent d'une bibliothèque chargée après eux).
 */
int
TclTypesRegisterOps(Tcl_Interp *interp, const TclTypeSpec *spec)
{
    TypeData *d = TclTypeGetData(interp);

    if (d == NULL || spec == NULL || spec->match == NULL
	    || spec->ops == NULL || spec->version != TCL_TYPE_OPS_VERSION
	    || spec->ops->version != TCL_TYPE_OPS_VERSION) {
	if (interp != NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type ops \"%s\": "
		    "version %d expected", (spec && spec->name) ? spec->name
		    : "?", TCL_TYPE_OPS_VERSION));
	}
	return TCL_ERROR;
    }
    if (d->nSpecs == d->capSpecs) {
	d->capSpecs = d->capSpecs ? 2 * d->capSpecs : 8;
	d->specs = (TclTypeSpec *) Tcl_Realloc(d->specs,
		d->capSpecs * sizeof(TclTypeSpec));
    }
    d->specs[d->nSpecs++] = *spec;
    d->opsGen++;
    return TCL_OK;
}

/*
 * Mode de contrôle (variable d'environnement TCL_TYPE_OPS) : "off", aucune
 * spécialisation ; "check", la spécialisation ET le chemin général, comparés
 * (texte et type) ; un écart est écrit sur stderr et le résultat général
 * l'emporte. Lu une fois.
 */
int
TclTypeOpsMode(void)
{
    static int mode = -1;

    if (mode < 0) {
	const char *e = getenv("TCL_TYPE_OPS");

	mode = (e == NULL) ? TCL_TYPE_OPS_ON : strcmp(e, "off") == 0
		? TCL_TYPE_OPS_OFF : strcmp(e, "check") == 0
		? TCL_TYPE_OPS_CHECK : TCL_TYPE_OPS_ON;
    }
    return mode;
}

/* Compare la valeur d'une spécialisation (OPS) à celle du chemin général
 * (GEN) ; 1 si égales. */
int
TclTypeOpsSame(const char *where, Tcl_Obj *ops, Tcl_Obj *gen)
{
    TclType *t1 = NULL, *t2 = NULL;
    int same;

    if (ops == NULL || gen == NULL) {
	same = (ops == gen);
    } else {
	TclAnnotInfo(ops, NULL, &t1, NULL, NULL);
	TclAnnotInfo(gen, NULL, &t2, NULL, NULL);
	same = (t1 == t2) && strcmp(Tcl_GetString(ops), Tcl_GetString(gen)) == 0;
    }
    if (!same) {
	fprintf(stderr, "type ops %s : \"%s\" (%s) au lieu de \"%s\" (%s)\n",
		where, ops ? Tcl_GetString(ops) : "NULL", t1 ? t1->name : "-",
		gen ? Tcl_GetString(gen) : "NULL", t2 ? t2->name : "-");
    }
    return same;
}

const TclTypeOps *
TclTypeOpsOf(const TclType *tp)
{
    TypeData *d;
    TclType *t = (TclType *) tp;
    Tcl_Size k;
    int best = 0, found = 0;

    if (tp == NULL || (d = tp->owner) == NULL || d->dead
	    || TclTypeOpsMode() == TCL_TYPE_OPS_OFF) {
	return NULL;
    }
    if (t->opsGen == d->opsGen) {
	return t->ops;
    }
    t->ops = NULL;
    for (k = 0; k < d->nSpecs; k++) {
	const TclTypeSpec *sp = &d->specs[k];

	if ((!found || sp->priority > best)
		&& sp->match(d->interp, tp, sp->clientData)) {
	    t->ops = sp->ops;
	    best = sp->priority;
	    found = 1;
	}
    }
    t->opsGen = d->opsGen;
    return t->ops;
}

/*
 * 23/11 : l'entrée des bibliothèques externes (version simplifiée, TIP 764).
 * Une extension la trouve par Tcl_GetAssocData(interp, "tclTypesOps", NULL)
 * (tclTypesOps.h) : la déclaration des spécialisations, la lecture d'un
 * type (opaque) et la fabrication d'une valeur typée.
 */
static int ExtKind(const TclType *tp) { return (int) tp->kind; }
static const char *ExtName(const TclType *tp) { return tp->name; }
static const TclType *ExtElem(const TclType *tp) { return tp->elem; }
static Tcl_Size ExtNFields(const TclType *tp)
{
    return tp->kind == TCLT_PRODUCT ? tp->nfields : 0;
}
static const char *ExtFieldName(const TclType *tp, Tcl_Size f)
{
    return (f >= 0 && f < ExtNFields(tp) && tp->fields[f].name)
	    ? Tcl_GetString(tp->fields[f].name) : NULL;
}
static const TclType *ExtFieldType(const TclType *tp, Tcl_Size f)
{
    return (f >= 0 && f < ExtNFields(tp)) ? tp->fields[f].type : NULL;
}
static Tcl_Obj *ExtWrap(Tcl_Interp *interp, const TclType *tp, Tcl_Obj *c)
{
    (void) interp;
    return TclAnnotWrapType(c, tp);
}

const TclTypesOpsApi tclTypeTypesOpsApi = {
    TCL_TYPE_OPS_VERSION,
    TclTypesRegisterOps,
    ExtKind, ExtName, ExtElem, ExtNFields, ExtFieldName, ExtFieldType,
    ExtWrap
};

const char *
TclTypeOpsName(const TclType *tp)
{
    const TclTypeOps *ops = TclTypeOpsOf(tp);

    return (ops != NULL && ops->name != NULL) ? ops->name : NULL;
}
