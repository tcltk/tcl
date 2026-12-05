/*
 * tclTypeRegisterOps.c --
 *
 *	Les spécialisations intégrées (voir TclTypesRegisterOps) : lecture
 *	rapide des listes de scalaires et des listes de produits typées.
 *	TIP « Types ».
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclTypes.h"
#include "tclAnnotInt.h"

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
