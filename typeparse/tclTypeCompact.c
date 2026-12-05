/*
 * tclTypeCompact.c --
 *
 *	Les représentations compactes : listes en cases (disposition, tampon,
 *	vues d'éléments, vues à pas, vues d'objets), lecture et écriture
 *	par chemin dans les cases. TIP « Représentations ».
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclTypes.h"
#include "tclAnnotInt.h"

/* v16v : les tests de forme, en ligne dans ce fichier (les fonctions
 * exportées d'une bibliothèque partagée ne s'y insèrent pas). */
/* les listes en cases (plus bas, « Forme compacte ») */
static Tcl_FreeInternalRepProc	FreeCompact;
static Tcl_DupInternalRepProc	DupCompact;
static Tcl_UpdateStringProc	UpdateStringOfCompact;
static Tcl_ObjTypeLengthProc	CompactLength;
static Tcl_ObjTypeIndexProc	CompactIndex;
static Tcl_ObjTypeReplaceProc	CompactReplace;
static Tcl_ObjTypeGetElements	CompactGetElements;

const Tcl_ObjType tclCompactListType = {
    "compactlist", FreeCompact, DupCompact, UpdateStringOfCompact, NULL,
    TCL_OBJTYPE_V2(CompactLength, CompactIndex, NULL, NULL,
	    CompactGetElements, NULL, CompactReplace, NULL)
};

static Tcl_FreeInternalRepProc	FreeCompactElem;
static Tcl_DupInternalRepProc	DupCompactElem;
static Tcl_UpdateStringProc	UpdateStringOfCompactElem;
static Tcl_ObjTypeLengthProc	CompactElemLength;
static Tcl_ObjTypeIndexProc	CompactElemIndex;
static Tcl_ObjTypeGetElements	CompactElemGetElements;
static Tcl_ObjTypeReplaceProc	CompactElemReplace;

/* 24/11 : une vue à pas sur les cases scalaires d'une liste en cases */
static Tcl_FreeInternalRepProc	FreeCompactView;
static Tcl_DupInternalRepProc	DupCompactView;
static Tcl_UpdateStringProc	UpdateStringOfCompactView;
static Tcl_ObjTypeLengthProc	CompactViewLength;
static Tcl_ObjTypeIndexProc	CompactViewIndex;
static Tcl_ObjTypeGetElements	CompactViewGetElements;

static Tcl_FreeInternalRepProc	FreeObjView;
static Tcl_DupInternalRepProc	DupObjView;
static Tcl_UpdateStringProc	UpdateStringOfObjView;
static Tcl_ObjTypeLengthProc	ObjViewLength;
static Tcl_ObjTypeIndexProc	ObjViewIndex;
static Tcl_ObjTypeGetElements	ObjViewGetElements;

const Tcl_ObjType tclObjViewType = {
    "objview", FreeObjView, DupObjView, UpdateStringOfObjView, NULL,
    TCL_OBJTYPE_V2(ObjViewLength, ObjViewIndex, NULL, NULL,
	    ObjViewGetElements, NULL, NULL, NULL)
};

const Tcl_ObjType tclCompactViewType = {
    "compactview", FreeCompactView, DupCompactView,
    UpdateStringOfCompactView, NULL,
    TCL_OBJTYPE_V2(CompactViewLength, CompactViewIndex, NULL, NULL,
	    CompactViewGetElements, NULL, NULL, NULL)
};

const Tcl_ObjType tclCompactElemType = {
    "compactelem", FreeCompactElem, DupCompactElem, UpdateStringOfCompactElem,
    NULL, TCL_OBJTYPE_V2(CompactElemLength, CompactElemIndex, NULL, NULL,
	    CompactElemGetElements, NULL, CompactElemReplace, NULL)
};
/* ====================================================================
 * Représentation compacte (prototype ; tcl::unsupported::compact on)
 * ====================================================================
 *
 * Le contenu V d'une liste list.T, quand T est un scalaire à taille fixe
 * (int(s,n), int(u,n) avec n = 8, 16, 32, 64 ; double, double(32|64)) ou un
 * produit de tels champs, devient un tableau de cases : une case par
 * élément, disposée comme le struct C équivalent (alignement naturel,
 * mesuré à la compilation : TclTypeAbiAlign). V reste un Tcl_Obj, de type
 * "compactlist", liste abstraite (longueur, index, remplacement) : le reste
 * de Tcl le voit comme une liste ; ce qui demande tous les éléments à la
 * fois (Tcl_ListObjGetElements) le convertit en liste ordinaire.
 *
 * EIAS : la forme compacte n'est prise que si chaque nombre est écrit sous
 * sa forme canonique (celle que Tcl regénère) et chaque élément aussi
 * (espaces) ; la chaîne de la liste entière, si elle existe, est gardée
 * telle quelle jusqu'à la première modification. Ainsi la chaîne d'une
 * valeur compacte est toujours celle qu'aurait la liste ordinaire.
 *
 * Pour le C : le type "compactlist" est enregistré (Tcl_GetObjType) ;
 * V->internalRep.twoPtrValue.ptr1 pointe sur un TclCompactBuf dont les
 * quatre premiers champs sont publics (voir typeparse/tclCompact.h). Le
 * pointeur data est valable tant que l'objet n'est pas modifié ni converti.
 */

/* Au-delà, une liste de taille fixe (développée noeud par noeud) n'est pas
 * mise en cases. */
#define COMPACT_MAX_NODES 4096

static int compactOn = 0;

/* tclCompactListType : en tête du fichier (v16v) */

/* ptr2 : ce qu'on fabrique à la demande et garde tant que V ne change
 * pas, pour que V reste compact : la liste ordinaire des éléments (à la
 * première demande de TOUS les éléments : lsort, lrange...) et une copie
 * en chaîne, que les conversions du noyau (string length...) convertissent
 * à la place de V. */
typedef struct CompactAux {
    Tcl_Obj *list;
    Tcl_Obj *conv;
} CompactAux;

#define COMPACT_AUX(o) ((CompactAux *) (o)->internalRep.twoPtrValue.ptr2)
#define COMPACT_CACHE(o) (COMPACT_AUX(o) ? COMPACT_AUX(o)->list : NULL)

static CompactAux *
CompactAuxOf(Tcl_Obj *objPtr)
{
    CompactAux *a = COMPACT_AUX(objPtr);

    if (a == NULL) {
	a = (CompactAux *) Tcl_Alloc(sizeof(CompactAux));
	a->list = a->conv = NULL;
	objPtr->internalRep.twoPtrValue.ptr2 = a;
    }
    return a;
}

static void
CompactDropCache(Tcl_Obj *objPtr)
{
    CompactAux *a = COMPACT_AUX(objPtr);

    if (a != NULL) {
	objPtr->internalRep.twoPtrValue.ptr2 = NULL;
	if (a->list != NULL) {
	    Tcl_DecrRefCount(a->list);
	}
	if (a->conv != NULL) {
	    Tcl_DecrRefCount(a->conv);
	}
	Tcl_Free(a);
    }
}

/*
 * Un élément produit d'une liste compacte, lu sans être recopié : une vue
 * (tampon partagé, début de la case, noeud). La liste qui change copie son
 * tampon s'il est partagé : la vue garde la valeur qu'elle a lue.
 */
typedef struct CompactElem {
    TclCompactBuf *b;
    size_t cell;		/* début de la case de l'élément */
    int node;			/* le produit vu (noeud de la disposition) */
    Tcl_Obj *cache;		/* liste ordinaire, à la demande */
} CompactElem;

/* tclCompactElemType : en tête du fichier (v16v) */

#define COMPACT_ELEM(o) ((CompactElem *) (o)->internalRep.twoPtrValue.ptr1)
static Tcl_Obj *NewCompactElemObj(TclCompactBuf *b, size_t cell, int node);

/* --- disposition --- */

static int
CompactScalar(const TclType *t, int *kindPtr, int *sizePtr)
{
    union { uint16_t u; unsigned char c[2]; } bo;
    int native;

    bo.u = 1;
    native = bo.c[0] ? TCLBIN_LE : TCLBIN_BE;
    if (t->binLink != NULL || t->binTag != NULL || t->binAt != NULL
	    || t->binDyn != NULL || t->bitWidth != 0) {
	return 0;
    }
    if (t->binEnd != TCLBIN_AUTO && t->binEnd != native) {
	return 0;
    }
    if (t->kind == TCLT_DOUBLE) {
	if (t->binKind == TCLBIN_NONE) {
	    *kindPtr = CN_FLT;
	    *sizePtr = 8;
	    return 1;
	}
	if (t->binKind == TCLBIN_FLOAT && (t->binSize == 4 || t->binSize == 8)) {
	    *kindPtr = CN_FLT;
	    *sizePtr = (int) t->binSize;
	    return 1;
	}
	return 0;
    }
    if (t->kind == TCLT_INT && (t->binKind == TCLBIN_SINT
	    || t->binKind == TCLBIN_UINT) && (t->binSize == 1
	    || t->binSize == 2 || t->binSize == 4 || t->binSize == 8)) {
	*kindPtr = (t->binKind == TCLBIN_SINT) ? CN_INT : CN_UINT;
	*sizePtr = (int) t->binSize;
	return 1;
    }
    return 0;
}

/* Compte les noeuds (ou -1 : pas de forme compacte). */
static int
CompactCount(const TclType *t, int depth)
{
    int k, s, n = 1, i, c;

    if (depth > 32) {
	return -1;
    }
    if (CompactScalar(t, &k, &s)) {
	return 1;
    }
    if (t->kind == TCLT_LIST) {
	/* list(n).T, n fixe, T en cases : un tableau C T[n] */
	if (t->arity < 1 || t->elem == NULL || t->binTag != NULL
		|| t->binAt != NULL || t->binDyn != NULL || t->binLink != NULL
		|| (c = CompactCount(t->elem, depth + 1)) < 0
		|| (Tcl_WideInt) c * t->arity >= COMPACT_MAX_NODES) {
	    return -1;
	}
	return 1 + (int) (c * t->arity);
    }
    if (t->kind != TCLT_PRODUCT || t->nfields < 1 || t->binTag != NULL
	    || t->binAt != NULL || t->binDyn != NULL) {
	return -1;
    }
    for (i = 0; i < t->nfields; i++) {
	if (t->fields[i].type == NULL
		|| (c = CompactCount(t->fields[i].type, depth + 1)) < 0) {
	    return -1;
	}
	n += c;
	if (n >= COMPACT_MAX_NODES) {
	    return -1;
	}
    }
    return n;
}

static size_t
AlignUp(size_t x, size_t a)
{
    return (x + a - 1) / a * a;
}

/* Remplit en préordre ; *off et *align avancent comme dans un struct C. */
static void
CompactFill(const TclType *t, const char *name, CNode *nodes, int *idx,
	size_t *off, size_t *align)
{
    int me = (*idx)++;
    CNode *nd = &nodes[me];
    int k, s, i;

    nd->name = name;
    nd->nsub = 1;
    nd->isList = 0;
    nd->index = -1;
    if (CompactScalar(t, &k, &s)) {
	size_t a = (size_t) TclTypeAbiAlign(k == CN_FLT, s * 8);

	*off = AlignUp(*off, a);
	nd->kind = k;
	nd->size = s;
	nd->off = *off;
	nd->nchild = 0;
	nd->nscal = 1;
	*off += (size_t) s;
	if (a > *align) {
	    *align = a;
	}
	return;
    }
    {
	/* un produit imbriqué est un struct imbriqué : il s'aligne et se
	 * complète comme tel */
	size_t inner = 0, ialign = 1, base;
	int first = *idx;

	nd->kind = CN_PROD;
	nd->nscal = 0;
	if (t->kind == TCLT_LIST) {
	    nd->isList = 1;
	    nd->nchild = (int) t->arity;
	    for (i = 0; i < t->arity; i++) {
		int child = *idx;

		CompactFill(t->elem, NULL, nodes, idx, &inner, &ialign);
		nodes[child].index = i;
	    }
	} else {
	    nd->nchild = (int) t->nfields;
	    for (i = 0; i < t->nfields; i++) {
		CompactFill(t->fields[i].type,
			Tcl_GetString(t->fields[i].name), nodes, idx, &inner,
			&ialign);
	    }
	}
	inner = AlignUp(inner, ialign);
	base = AlignUp(*off, ialign);
	for (i = first; i < *idx; i++) {
	    nodes[i].off += base;
	    if (nodes[i].kind != CN_PROD) {
		nd->nscal++;
	    }
	}
	nd->off = base;
	nd->nsub = *idx - me;
	*off = base + inner;
	if (ialign > *align) {
	    *align = ialign;
	}
    }
}

TclCompactLayout *
TclCompactLayoutOf(TclType *et)
{
    TclCompactLayout *lay;
    int n, idx = 0;
    size_t off = 0, align = 1;

    if (et->compactState != 0) {
	return et->compact;
    }
    n = CompactCount(et, 0);
    if (n < 0) {
	et->compactState = -1;
	return NULL;
    }
    lay = (TclCompactLayout *) Tcl_Alloc(sizeof(TclCompactLayout)
	    + (size_t) (n - 1) * sizeof(CNode));
    memset(lay, 0, sizeof(TclCompactLayout) + (size_t) (n - 1) * sizeof(CNode));
    CompactFill(et, NULL, lay->node, &idx, &off, &align);
    lay->nnodes = n;
    lay->align = align;
    lay->size = AlignUp(off, align);
    lay->refCount = 1;			/* celle du type */
    et->compact = lay;
    et->compactState = 1;
    return lay;
}

void
TclCompactLayoutRelease(TclCompactLayout *lay)
{
    if (lay != NULL && --lay->refCount == 0) {
	Tcl_Free(lay);
    }
}

/* --- cases --- */

static int
EncodeScalar(const CNode *nd, Tcl_Obj *o, unsigned char *p, int norm)
{
    char buf[TCL_DOUBLE_SPACE + 32];
    int pure;

    o = TCL_ANNOT_CONTENT(o);
    if (nd->kind == CN_FLT) {
	double d;

	pure = norm || (TclHasInternalRep(o, &tclDoubleType) && o->bytes == NULL);
	if (Tcl_GetDoubleFromObj(NULL, o, &d) != TCL_OK) {
	    return 0;
	}
	if (nd->size == 4) {
	    float f = (float) d;

	    if ((double) f != d && d == d && !norm) {
		return 0;		/* pas exactement un float */
	    }
	    memcpy(p, &f, 4);
	} else {
	    memcpy(p, &d, 8);
	}
	if (!pure) {
	    Tcl_PrintDouble(NULL, d, buf);
	    if (strcmp(Tcl_GetString(o), buf) != 0) {
		return 0;		/* forme non canonique : 1, 0x10, 1e3 */
	    }
	}
	return 1;
    }
    pure = norm || (TclHasInternalRep(o, &tclIntType) && o->bytes == NULL);
    if (nd->kind == CN_UINT) {
	Tcl_WideUInt u;

	if (Tcl_GetWideUIntFromObj(NULL, o, &u) != TCL_OK
		|| (nd->size < 8 && u >> (nd->size * 8) != 0)) {
	    return 0;
	}
	switch (nd->size) {
	case 1: { uint8_t v = (uint8_t) u; memcpy(p, &v, 1); break; }
	case 2: { uint16_t v = (uint16_t) u; memcpy(p, &v, 2); break; }
	case 4: { uint32_t v = (uint32_t) u; memcpy(p, &v, 4); break; }
	default: { uint64_t v = (uint64_t) u; memcpy(p, &v, 8); break; }
	}
	if (!pure) {
	    snprintf(buf, sizeof(buf), "%llu", (unsigned long long) u);
	    if (strcmp(Tcl_GetString(o), buf) != 0) {
		return 0;
	    }
	}
	return 1;
    } else {
	Tcl_WideInt w;

	if (Tcl_GetWideIntFromObj(NULL, o, &w) != TCL_OK) {
	    return 0;
	}
	if (nd->size < 8) {
	    Tcl_WideInt lim = (Tcl_WideInt) 1 << (nd->size * 8 - 1);

	    if (w < -lim || w >= lim) {
		return 0;
	    }
	}
	switch (nd->size) {
	case 1: { int8_t v = (int8_t) w; memcpy(p, &v, 1); break; }
	case 2: { int16_t v = (int16_t) w; memcpy(p, &v, 2); break; }
	case 4: { int32_t v = (int32_t) w; memcpy(p, &v, 4); break; }
	default: { int64_t v = (int64_t) w; memcpy(p, &v, 8); break; }
	}
	if (!pure) {
	    snprintf(buf, sizeof(buf), "%lld", (long long) w);
	    if (strcmp(Tcl_GetString(o), buf) != 0) {
		return 0;
	    }
	}
	return 1;
    }
}

static void
FormatScalar(const CNode *nd, const unsigned char *p, Tcl_DString *ds)
{
    char buf[TCL_DOUBLE_SPACE + 32];

    switch (nd->kind) {
    case CN_FLT:
	if (nd->size == 4) {
	    float f;

	    memcpy(&f, p, 4);
	    Tcl_PrintDouble(NULL, (double) f, buf);
	} else {
	    double d;

	    memcpy(&d, p, 8);
	    Tcl_PrintDouble(NULL, d, buf);
	}
	break;
    case CN_INT: {
	long long w = 0;

	switch (nd->size) {
	case 1: { int8_t v; memcpy(&v, p, 1); w = v; break; }
	case 2: { int16_t v; memcpy(&v, p, 2); w = v; break; }
	case 4: { int32_t v; memcpy(&v, p, 4); w = v; break; }
	default: { int64_t v; memcpy(&v, p, 8); w = v; break; }
	}
	snprintf(buf, sizeof(buf), "%lld", w);
	break;
    }
    default: {
	unsigned long long u = 0;

	switch (nd->size) {
	case 1: { uint8_t v; memcpy(&v, p, 1); u = v; break; }
	case 2: { uint16_t v; memcpy(&v, p, 2); u = v; break; }
	case 4: { uint32_t v; memcpy(&v, p, 4); u = v; break; }
	default: { uint64_t v; memcpy(&v, p, 8); u = v; break; }
	}
	snprintf(buf, sizeof(buf), "%llu", u);
	break;
    }
    }
    Tcl_DStringAppend(ds, buf, TCL_AUTO_LENGTH);
}

Tcl_Obj *
TclCompactDecodeScalar(const CNode *nd, const unsigned char *p)
{
    switch (nd->kind) {
    case CN_FLT:
	if (nd->size == 4) {
	    float f;

	    memcpy(&f, p, 4);
	    return Tcl_NewDoubleObj((double) f);
	} else {
	    double d;

	    memcpy(&d, p, 8);
	    return Tcl_NewDoubleObj(d);
	}
    case CN_INT:
	switch (nd->size) {
	case 1: { int8_t v; memcpy(&v, p, 1); return Tcl_NewWideIntObj(v); }
	case 2: { int16_t v; memcpy(&v, p, 2); return Tcl_NewWideIntObj(v); }
	case 4: { int32_t v; memcpy(&v, p, 4); return Tcl_NewWideIntObj(v); }
	default: { int64_t v; memcpy(&v, p, 8); return Tcl_NewWideIntObj(v); }
	}
    default:
	switch (nd->size) {
	case 1: { uint8_t v; memcpy(&v, p, 1); return Tcl_NewWideIntObj(v); }
	case 2: { uint16_t v; memcpy(&v, p, 2); return Tcl_NewWideIntObj(v); }
	case 4: { uint32_t v; memcpy(&v, p, 4); return Tcl_NewWideIntObj(v); }
	default: { uint64_t v; memcpy(&v, p, 8); return Tcl_NewWideUIntObj(v); }
	}
    }
}

/* Texte d'un noeud (sans quotation extérieure). Rend l'indice suivant. */
static int
FormatNode(const CNode *nodes, int i, const unsigned char *cell,
	Tcl_DString *ds)
{
    const CNode *nd = &nodes[i];
    int k, j = i + 1;

    if (nd->kind != CN_PROD) {
	FormatScalar(nd, cell + nd->off, ds);
	return j;
    }
    for (k = 0; k < nd->nchild; k++) {
	Tcl_DString sub;
	int flags;
	Tcl_Size len;
	char *q;

	if (k > 0) {
	    Tcl_DStringAppend(ds, " ", 1);
	}
	Tcl_DStringInit(&sub);
	j = FormatNode(nodes, j, cell, &sub);
	len = Tcl_ScanCountedElement(Tcl_DStringValue(&sub),
		Tcl_DStringLength(&sub), &flags);
	q = (char *) Tcl_Alloc(len + 1);
	len = Tcl_ConvertCountedElement(Tcl_DStringValue(&sub),
		Tcl_DStringLength(&sub), q,
		flags | (k > 0 ? TCL_DONT_QUOTE_HASH : 0));
	Tcl_DStringAppend(ds, q, len);
	Tcl_Free(q);
	Tcl_DStringFree(&sub);
    }
    return j;
}

/* Encode un élément (contenu, éventuellement annoté) ; -1 si impossible. */
static int
EncodeNode(const CNode *nodes, int i, Tcl_Obj *o, unsigned char *cell,
	int norm)
{
    const CNode *nd = &nodes[i];
    Tcl_Obj **ev;
    Tcl_Size n, k;
    int j = i + 1;

    if (nd->kind != CN_PROD) {
	return EncodeScalar(nd, o, cell + nd->off, norm) ? j : -1;
    }
    o = TCL_ANNOT_CONTENT(o);
    if (o->typePtr == &tclCompactElemType && o->bytes == NULL) {
	/* une vue sur une case de même disposition : copie des octets */
	CompactElem *ce = COMPACT_ELEM(o);
	const CNode *src = &ce->b->lay->node[ce->node];

	if (src->nsub == nd->nsub && memcmp(src, nd, (size_t) nd->nsub
		* sizeof(CNode)) == 0) {
	    /* mêmes noeuds, décalages compris : la case entière ou la partie */
	    size_t lo = nd->off, hi = lo;
	    int q;

	    for (q = i; q < i + nd->nsub; q++) {
		if (nodes[q].kind != CN_PROD
			&& nodes[q].off + (size_t) nodes[q].size > hi) {
		    hi = nodes[q].off + (size_t) nodes[q].size;
		}
	    }
	    memcpy(cell + lo, ce->b->data + ce->cell + lo, hi - lo);
	    return i + nd->nsub;
	}
    }
    if (Tcl_ListObjGetElements(NULL, o, &n, &ev) != TCL_OK
	    || n != nd->nchild) {
	return -1;
    }
    for (k = 0; k < n; k++) {
	j = EncodeNode(nodes, j, ev[k], cell, norm);
	if (j < 0) {
	    return -1;
	}
    }
    if (o->bytes != NULL && !norm) {
	/* le texte de l'élément doit être celui qu'on regénérera */
	Tcl_DString ds;
	int same;

	Tcl_DStringInit(&ds);
	FormatNode(nodes, i, cell, &ds);
	same = (Tcl_DStringLength(&ds) == o->length
		&& memcmp(Tcl_DStringValue(&ds), o->bytes, o->length) == 0);
	Tcl_DStringFree(&ds);
	if (!same) {
	    return -1;
	}
    }
    return j;
}

/* Un noeud d'une case du tampon b : vue pour un produit, nombre sinon. */
Tcl_Obj *
TclCompactPart(TclCompactBuf *b, size_t cell, int node)
{
    const CNode *nd = &b->lay->node[node];

    if (nd->kind == CN_PROD) {
	return NewCompactElemObj(b, cell, node);
    }
    return TclCompactDecodeScalar(nd, b->data + cell + nd->off);
}

static Tcl_Obj *
DecodeNode(const CNode *nodes, int *ip, const unsigned char *cell)
{
    const CNode *nd = &nodes[(*ip)++];
    Tcl_Obj *l;
    int k;

    if (nd->kind != CN_PROD) {
	return TclCompactDecodeScalar(nd, cell + nd->off);
    }
    l = Tcl_NewListObj(0, NULL);
    for (k = 0; k < nd->nchild; k++) {
	Tcl_ListObjAppendElement(NULL, l, DecodeNode(nodes, ip, cell));
    }
    return l;
}

/* --- le tampon --- */

static TclCompactBuf *
NewCompactBuf(TclType *et, TclCompactLayout *lay, Tcl_Size cap)
{
    TclCompactBuf *b = (TclCompactBuf *) Tcl_Alloc(sizeof(TclCompactBuf));
    size_t bytes = (size_t) (cap > 0 ? cap : 1) * lay->size;

    b->data = (unsigned char *) Tcl_Alloc(bytes);
    if (lay->node[0].kind == CN_PROD) {
	memset(b->data, 0, bytes);	/* remplissage d'alignement : 0 */
    }					/* (un scalaire : tout est écrit) */
    b->n = 0;
    b->cap = cap > 0 ? cap : 1;
    b->stride = lay->size;
    b->elemType = et->name;
    b->refCount = 1;
    b->et = et;
    TclTypeHold(et);			/* v16u : b->et, b->elemType */
    b->lay = lay;
    b->norm = 0;
    lay->refCount++;
    return b;
}

static void
ReleaseCompactBuf(TclCompactBuf *b)
{
    if (--b->refCount == 0) {
	TclCompactLayoutRelease(b->lay);
	Tcl_Free(b->data);
	TclTypeRelease(b->et);
	Tcl_Free(b);
    }
}

static void
FreeCompact(Tcl_Obj *objPtr)
{
    CompactDropCache(objPtr);
    ReleaseCompactBuf(COMPACT_BUF(objPtr));
    objPtr->typePtr = NULL;
}

static void
DupCompact(Tcl_Obj *srcPtr, Tcl_Obj *dupPtr)
{
    TclCompactBuf *b = COMPACT_BUF(srcPtr);
    Tcl_ObjInternalRep ir;

    b->refCount++;			/* partagé ; copie à l'écriture */
    ir.twoPtrValue.ptr1 = b;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(dupPtr, &tclCompactListType, &ir);
}

static void
UpdateStringOfCompact(Tcl_Obj *objPtr)
{
    TclCompactBuf *b = COMPACT_BUF(objPtr);
    Tcl_DString ds, el;
    Tcl_Size i, len;
    int flags;
    char *q;

    Tcl_DStringInit(&ds);
    for (i = 0; i < b->n; i++) {
	if (i > 0) {
	    Tcl_DStringAppend(&ds, " ", 1);
	}
	Tcl_DStringInit(&el);
	FormatNode(b->lay->node, 0, b->data + (size_t) i * b->stride, &el);
	len = Tcl_ScanCountedElement(Tcl_DStringValue(&el),
		Tcl_DStringLength(&el), &flags);
	q = (char *) Tcl_Alloc(len + 1);
	len = Tcl_ConvertCountedElement(Tcl_DStringValue(&el),
		Tcl_DStringLength(&el), q,
		flags | (i > 0 ? TCL_DONT_QUOTE_HASH : 0));
	Tcl_DStringAppend(&ds, q, len);
	Tcl_Free(q);
	Tcl_DStringFree(&el);
    }
    Tcl_InitStringRep(objPtr, Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
}

static Tcl_Size
CompactLength(Tcl_Obj *objPtr)
{
    return COMPACT_BUF(objPtr)->n;
}

static int
CompactIndex(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Size index,
	Tcl_Obj **elemPtr)
{
    TclCompactBuf *b = COMPACT_BUF(objPtr);
    int i = 0;

    (void) interp;
    if (index < 0 || index >= b->n) {
	*elemPtr = NULL;
	return TCL_OK;
    }
    (void) i;
    *elemPtr = TclCompactPart(b, (size_t) index * b->stride, 0);
    return TCL_OK;
}

/* Liste ordinaire des éléments (refcount 0). */
static Tcl_Obj *
CompactMaterialize(TclCompactBuf *b)
{
    Tcl_Obj *l = Tcl_NewListObj(b->n, NULL);
    Tcl_Size k;

    for (k = 0; k < b->n; k++) {
	int i = 0;

	Tcl_ListObjAppendElement(NULL, l, DecodeNode(b->lay->node, &i,
		b->data + (size_t) k * b->stride));
    }
    return l;
}

static int
CompactGetElements(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Size *objcPtr,
	Tcl_Obj ***objvPtr)
{
    CompactAux *a = CompactAuxOf(objPtr);

    if (a->list == NULL) {
	a->list = CompactMaterialize(COMPACT_BUF(objPtr));
	Tcl_IncrRefCount(a->list);
    }
    return Tcl_ListObjGetElements(interp, a->list, objcPtr, objvPtr);
}

/* La copie en chaîne de V, que les conversions du noyau peuvent
 * transformer sans défaire la forme compacte. */
Tcl_Obj *
TclCompactConv(Tcl_Obj *v)
{
    CompactAux *a;

    if (v->typePtr != &tclCompactListType) {
	return v;
    }
    a = CompactAuxOf(v);
    if (a->conv == NULL) {
	Tcl_Size len;
	const char *s = Tcl_GetStringFromObj(v, &len);

	a->conv = Tcl_NewStringObj(s, len);
	Tcl_IncrRefCount(a->conv);
    }
    return a->conv;
}

/* Le cache des éléments d'un V compact (pour l'enveloppe des éléments
 * d'une valeur annotée), ou NULL. */
Tcl_Obj *
TclCompactCache(Tcl_Obj *v)
{
    Tcl_Size n;
    Tcl_Obj **ev;

    if (v->typePtr != &tclCompactListType) {
	return NULL;
    }
    CompactGetElements(NULL, v, &n, &ev);
    return COMPACT_CACHE(v);
}

static int
CompactReplace(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Size first,
	Tcl_Size numToDelete, Tcl_Size numToInsert, Tcl_Obj *const insertObjs[])
{
    TclCompactBuf *b = COMPACT_BUF(objPtr), *nb;
    size_t st = b->stride;
    unsigned char *tmp = NULL;
    Tcl_Size k, n = b->n, newn;
    int ok = 1;

    if (first < 0) {
	first = 0;
    }
    if (first > n) {
	first = n;
    }
    if (numToDelete < 0) {
	numToDelete = 0;
    }
    if (first + numToDelete > n) {
	numToDelete = n - first;
    }
    if (numToInsert > 0) {
	tmp = (unsigned char *) Tcl_Alloc((size_t) numToInsert * st);
	memset(tmp, 0, (size_t) numToInsert * st);
	for (k = 0; k < numToInsert && ok; k++) {
	    /* une case ne contient que des éléments valides pour le type */
	    ok = TclTypeValidate(NULL, b->et, TCL_ANNOT_CONTENT(insertObjs[k]),
		    -1, NULL) == TCL_OK
		    && EncodeNode(b->lay->node, 0, insertObjs[k],
			    tmp + (size_t) k * st, b->norm) >= 0;
	}
    }
    if (!ok) {
	/* repli : liste ordinaire */
	Tcl_Obj *l = CompactMaterialize(b), **ev;
	Tcl_Size ln;
	int rc;

	Tcl_Free(tmp);
	Tcl_IncrRefCount(l);
	rc = Tcl_ListObjReplace(interp, l, first, numToDelete, numToInsert,
		insertObjs);
	if (rc == TCL_OK) {
	    Tcl_ListObjGetElements(NULL, l, &ln, &ev);
	    Tcl_SetListObj(objPtr, ln, ev);
	}
	Tcl_DecrRefCount(l);
	return rc;
    }
    newn = n - numToDelete + numToInsert;
    if (b->refCount > 1 || newn > b->cap) {
	Tcl_Size cap = (newn > b->cap) ? (newn < 2 * b->cap ? 2 * b->cap : newn)
		: b->cap;
	Tcl_ObjInternalRep ir;

	nb = NewCompactBuf(b->et, b->lay, cap);
	nb->norm = b->norm;
	memcpy(nb->data, b->data, (size_t) first * st);
	if (numToInsert > 0) {
	    memcpy(nb->data + (size_t) first * st, tmp, (size_t) numToInsert * st);
	}
	memcpy(nb->data + (size_t) (first + numToInsert) * st,
		b->data + (size_t) (first + numToDelete) * st,
		(size_t) (n - first - numToDelete) * st);
	nb->n = newn;
	b->refCount++;			/* garder b pendant le remplacement */
	ir.twoPtrValue.ptr1 = nb;
	ir.twoPtrValue.ptr2 = NULL;
	Tcl_StoreInternalRep(objPtr, &tclCompactListType, &ir);	/* libère b */
	ReleaseCompactBuf(b);
    } else {
	memmove(b->data + (size_t) (first + numToInsert) * st,
		b->data + (size_t) (first + numToDelete) * st,
		(size_t) (n - first - numToDelete) * st);
	if (numToInsert > 0) {
	    memcpy(b->data + (size_t) first * st, tmp, (size_t) numToInsert * st);
	}
	b->n = newn;
    }
    Tcl_Free(tmp);
    if (objPtr->typePtr == &tclCompactListType) {
	CompactDropCache(objPtr);
    }
    TclInvalidateStringRep(objPtr);
    return TCL_OK;
}

/* --- vues d'éléments --- */

static Tcl_Obj *
NewCompactElemObj(TclCompactBuf *b, size_t cell, int node)
{
    CompactElem *ce = (CompactElem *) Tcl_Alloc(sizeof(CompactElem));
    Tcl_Obj *o = Tcl_NewObj();
    Tcl_ObjInternalRep ir;

    ce->b = b;
    b->refCount++;
    ce->cell = cell;
    ce->node = node;
    ce->cache = NULL;
    ir.twoPtrValue.ptr1 = ce;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(o, &tclCompactElemType, &ir);
    TclInvalidateStringRep(o);
    return o;
}

static void
FreeCompactElem(Tcl_Obj *objPtr)
{
    CompactElem *ce = COMPACT_ELEM(objPtr);

    if (ce->cache != NULL) {
	Tcl_DecrRefCount(ce->cache);
    }
    ReleaseCompactBuf(ce->b);
    Tcl_Free(ce);
    objPtr->typePtr = NULL;
}

static void
DupCompactElem(Tcl_Obj *srcPtr, Tcl_Obj *dupPtr)
{
    CompactElem *src = COMPACT_ELEM(srcPtr);
    CompactElem *ce = (CompactElem *) Tcl_Alloc(sizeof(CompactElem));
    Tcl_ObjInternalRep ir;

    *ce = *src;
    ce->cache = NULL;
    ce->b->refCount++;
    ir.twoPtrValue.ptr1 = ce;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(dupPtr, &tclCompactElemType, &ir);
}

static void
UpdateStringOfCompactElem(Tcl_Obj *objPtr)
{
    CompactElem *ce = COMPACT_ELEM(objPtr);
    Tcl_DString ds;

    Tcl_DStringInit(&ds);
    FormatNode(ce->b->lay->node, ce->node, ce->b->data + ce->cell, &ds);
    Tcl_InitStringRep(objPtr, Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
}

static Tcl_Size
CompactElemLength(Tcl_Obj *objPtr)
{
    CompactElem *ce = COMPACT_ELEM(objPtr);

    return ce->b->lay->node[ce->node].nchild;
}

static int
CompactElemChild(CompactElem *ce, Tcl_Size k)
{
    const CNode *nodes = ce->b->lay->node;
    int j = ce->node + 1;
    Tcl_Size c;

    for (c = 0; c < k; c++) {
	j += nodes[j].nsub;
    }
    return j;
}

static int
CompactElemIndex(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Size index,
	Tcl_Obj **elemPtr)
{
    CompactElem *ce = COMPACT_ELEM(objPtr);

    (void) interp;
    if (index < 0 || index >= ce->b->lay->node[ce->node].nchild) {
	*elemPtr = NULL;
	return TCL_OK;
    }
    *elemPtr = TclCompactPart(ce->b, ce->cell, CompactElemChild(ce, index));
    return TCL_OK;
}

static int
CompactElemGetElements(Tcl_Interp *interp, Tcl_Obj *objPtr,
	Tcl_Size *objcPtr, Tcl_Obj ***objvPtr)
{
    CompactElem *ce = COMPACT_ELEM(objPtr);

    if (ce->cache == NULL) {
	Tcl_Size k, n = ce->b->lay->node[ce->node].nchild;

	ce->cache = Tcl_NewListObj(n, NULL);
	Tcl_IncrRefCount(ce->cache);
	for (k = 0; k < n; k++) {
	    Tcl_ListObjAppendElement(NULL, ce->cache,
		    TclCompactPart(ce->b, ce->cell, CompactElemChild(ce, k)));
	}
    }
    return Tcl_ListObjGetElements(interp, ce->cache, objcPtr, objvPtr);
}

/* Modifier une vue : elle devient une liste ordinaire. */
static int
CompactElemReplace(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Size first,
	Tcl_Size numToDelete, Tcl_Size numToInsert, Tcl_Obj *const insertObjs[])
{
    Tcl_Obj **ev, *l;
    Tcl_Size n;
    int rc;

    if (CompactElemGetElements(interp, objPtr, &n, &ev) != TCL_OK) {
	return TCL_ERROR;
    }
    l = Tcl_NewListObj(n, ev);
    Tcl_IncrRefCount(l);
    rc = Tcl_ListObjReplace(interp, l, first, numToDelete, numToInsert,
	    insertObjs);
    if (rc == TCL_OK) {
	Tcl_ListObjGetElements(NULL, l, &n, &ev);
	Tcl_SetListObj(objPtr, n, ev);
    }
    Tcl_DecrRefCount(l);
    return rc;
}

/* --- interface --- */

int
(TclIsCompact)(Tcl_Obj *v)
{
    return v != NULL && v->typePtr == &tclCompactListType;
}

int
(TclIsCompactElem)(Tcl_Obj *v)
{
    return v != NULL && v->typePtr == &tclCompactElemType;
}

int
TclCompactHolds(Tcl_Obj *v, const TclType *et, Tcl_Size *nPtr)
{
    if (v == NULL || v->typePtr != &tclCompactListType
	    || COMPACT_BUF(v)->et != et) {
	return 0;
    }
    if (nPtr != NULL) {
	*nPtr = COMPACT_BUF(v)->n;
    }
    return 1;
}

/*
 * Le champ idx d'une vue sur une case (produit en cases), s'il est un
 * nombre : lu dans la case, objet neuf (refcount 0) ; NULL sinon (pas une
 * vue, champ hors bornes, champ produit).
 */
Tcl_Obj *
TclCompactFieldNumber(Tcl_Obj *o, Tcl_Size idx)
{
    CompactElem *ce;
    const CNode *nd;

    if (o == NULL || o->typePtr != &tclCompactElemType) {
	return NULL;
    }
    ce = COMPACT_ELEM(o);
    if (idx < 0 || idx >= ce->b->lay->node[ce->node].nchild) {
	return NULL;
    }
    nd = &ce->b->lay->node[CompactElemChild(ce, idx)];
    if (nd->kind == CN_PROD) {
	return NULL;
    }
    return TclCompactDecodeScalar(nd, ce->b->data + ce->cell + nd->off);
}

Tcl_Obj *
TclCompactElement(Tcl_Obj *v, Tcl_Size i)
{
    Tcl_Obj *e = NULL;

    if (v->typePtr == &tclCompactViewType) {
	CompactViewIndex(NULL, v, i, &e);	/* 24/11 : une vue */
	return e;
    }
    CompactIndex(NULL, v, i, &e);
    return e;
}

/*
 * Lecture directe d'une partie par chemin : l'élément idx, puis les champs
 * names[0..nnames-1] (des produits). Rend le contenu neuf (refcount 0) et
 * son type, ou NULL si le chemin ne se suit pas ici (le chemin ordinaire
 * dira l'erreur). *usedPtr : nombre de noms consommés (tous).
 */
/* Le noeud (et son type) désigné par names dans une case du tampon b ;
 * -1 si le chemin ne se suit pas ici. */
static int
CompactWalkFrom(TclCompactBuf *b, int i, TclType *t, Tcl_Size nnames,
	const char *const names[], TclType **tpPtr)
{
    Tcl_Size k;

    for (k = 0; k < nnames; k++) {
	const CNode *nd = &b->lay->node[i];
	Tcl_Size f, c;
	int j;

	if (nd->kind != CN_PROD) {
	    return -1;
	}
	if (nd->isList && t->kind == TCLT_LIST) {
	    /* un rang écrit en chiffres ; le reste (end, i+1...) au chemin
	     * ordinaire */
	    const char *q = names[k];

	    if (*q == '\0' || (q[0] == '0' && q[1] != '\0')) {
		return -1;
	    }
	    for (f = 0; *q; q++) {
		if (*q < '0' || *q > '9' || f > nd->nchild) {
		    return -1;
		}
		f = f * 10 + (*q - '0');
	    }
	} else if (!nd->isList && t->kind == TCLT_PRODUCT) {
	    f = TclTypeFieldIndex(t, names[k]);
	} else {
	    return -1;
	}
	if (f < 0 || f >= nd->nchild) {
	    return -1;
	}
	for (j = i + 1, c = 0; c < f; c++) {
	    j += b->lay->node[j].nsub;
	}
	i = j;
	t = (t->kind == TCLT_LIST) ? t->elem : t->fields[f].type;
    }
    *tpPtr = t;
    return i;
}

static int
CompactWalk(TclCompactBuf *b, Tcl_Size nnames, const char *const names[],
	TclType **tpPtr)
{
    return CompactWalkFrom(b, 0, b->et, nnames, names, tpPtr);
}

/*
 * Idem depuis une vue sur une case (une ligne d'une matrice, une matrice
 * d'un lot), vue typée vt : la partie names lue dans la case (contenu neuf,
 * refcount 0, et son type), ou NULL.
 */
Tcl_Obj *
TclCompactViewReadPath(Tcl_Obj *view, TclType *vt, Tcl_Size nnames,
	const char *const names[], TclType **tpPtr)
{
    CompactElem *ce;
    int i;

    if (view == NULL || view->typePtr != &tclCompactElemType || nnames < 1) {
	return NULL;
    }
    ce = COMPACT_ELEM(view);
    i = CompactWalkFrom(ce->b, ce->node, vt, nnames, names, tpPtr);
    if (i < 0) {
	return NULL;
    }
    return DecodeNode(ce->b->lay->node, &i, ce->b->data + ce->cell);
}

Tcl_Obj *
TclCompactReadPath(Tcl_Obj *v, Tcl_Size idx, Tcl_Size nnames,
	const char *const names[], TclType **tpPtr)
{
    TclCompactBuf *b;
    int i;

    if (v->typePtr != &tclCompactListType) {
	return NULL;
    }
    b = COMPACT_BUF(v);
    if (idx < 0 || idx >= b->n
	    || (i = CompactWalk(b, nnames, names, tpPtr)) < 0) {
	return NULL;
    }
    return DecodeNode(b->lay->node, &i, b->data + (size_t) idx * b->stride);
}

/*
 * v18m : L(i.j...) numérique d'une liste en cases, le chemin gardé. La
 * marche dans la disposition (CompactWalk) ne dépend que de la disposition
 * et des noms : elle est gardée par fil, dans 64 cases choisies par
 * l'adresse de l'objet d'index (le littéral du bytecode), vérifiées par le
 * texte et par la disposition (tenue par la case, libérée à la sortie du
 * fil). Seul le rang, écrit en chiffres, est gardé tel quel ; il est revu
 * contre la longueur à chaque lecture.
 */

#define CPATH_SLOTS 64
#define CPATH_TEXT 40

typedef struct CPathEntry {
    Tcl_Obj *key;		/* sans référence : vérifiée par le texte */
    TclCompactLayout *lay;	/* tenue */
    TclType *tp;		/* le type de la partie */
    Tcl_Size len, idx;
    int node;
    char text[CPATH_TEXT];
} CPathEntry;

typedef struct CPathCache {
    int init;
    CPathEntry e[CPATH_SLOTS];
} CPathCache;

static Tcl_ThreadDataKey cpathKey;
#ifdef SELF_TLS
static SELF_TLS CPathCache *cpathTls = NULL;	/* (sans Tcl_GetThreadData) */
#endif

static void
CPathExit(TCL_UNUSED(void *))
{
    CPathCache *c = (CPathCache *) Tcl_GetThreadData(&cpathKey,
	    sizeof(CPathCache));
    int k;

    for (k = 0; k < CPATH_SLOTS; k++) {
	TclCompactLayoutRelease(c->e[k].lay);
	c->e[k].lay = NULL;
	c->e[k].key = NULL;
    }
#ifdef SELF_TLS
    cpathTls = NULL;
#endif
}

static CPathCache *
CPathGet(void)
{
    CPathCache *c;

#ifdef SELF_TLS
    if (cpathTls != NULL) {
	return cpathTls;
    }
#endif
    c = (CPathCache *) Tcl_GetThreadData(&cpathKey, sizeof(CPathCache));
    if (!c->init) {
	c->init = 1;
	Tcl_CreateThreadExitHandler(CPathExit, NULL);
    }
#ifdef SELF_TLS
    cpathTls = c;
#endif
    return c;
}

#define CPATH_SLOT(key) \
    ((int) (((uintptr_t) (key) >> 4) % CPATH_SLOTS))

/* la partie, si le chemin de key est gardé pour la disposition de v ;
 * sinon NULL (l'appelant fait la lecture ordinaire puis TclCompactPathKeep) */
Tcl_Obj *
TclCompactReadKept(Tcl_Obj *v, Tcl_Obj *key, TclType **tpPtr)
{
    CPathCache *c;
    CPathEntry *e;
    TclCompactBuf *b;
    Tcl_Size len;
    const char *t;
    const CNode *nd;

    if (v->typePtr != &tclCompactListType) {
	return NULL;
    }
    b = COMPACT_BUF(v);
    c = CPathGet();
    e = &c->e[CPATH_SLOT(key)];
    if (e->key != key || e->lay != b->lay || e->idx >= b->n) {
	return NULL;
    }
    t = Tcl_GetStringFromObj(key, &len);
    if (len != e->len || memcmp(t, e->text, (size_t) len) != 0) {
	return NULL;
    }
    nd = &b->lay->node[e->node];
    *tpPtr = e->tp;
    return TclCompactDecodeScalar(nd, b->data + (size_t) e->idx * b->stride + nd->off);
}

/* garde le chemin key (rang idx écrit en chiffres, puis names) pour la
 * disposition de v, si la partie est un scalaire */
void
TclCompactPathKeep(Tcl_Obj *v, Tcl_Obj *key, Tcl_Size idx, Tcl_Size nnames,
	const char *const names[])
{
    CPathCache *c;
    CPathEntry *e;
    TclCompactBuf *b;
    TclType *tp;
    Tcl_Size len;
    const char *t;
    int i;

    if (v->typePtr != &tclCompactListType) {
	return;
    }
    b = COMPACT_BUF(v);
    t = Tcl_GetStringFromObj(key, &len);
    if (len >= CPATH_TEXT || (i = CompactWalk(b, nnames, names, &tp)) < 0
	    || b->lay->node[i].kind == CN_PROD) {
	return;
    }
    c = CPathGet();
    e = &c->e[CPATH_SLOT(key)];
    if (e->lay != b->lay) {
	TclCompactLayoutRelease(e->lay);
	e->lay = b->lay;
	e->lay->refCount++;
    }
    e->key = key;
    e->tp = tp;
    e->idx = idx;
    e->node = i;
    e->len = len;
    memcpy(e->text, t, (size_t) len);
}

/*
 * v18m : le programme en ligne droite d'un corps-expression (tclTypes.c,
 * TclTypedProcStraight) lit des nombres dans des cases et écrit le résultat
 * dans des cases neuves, sans objet entre les deux.
 */

/* le décalage dans la case de l'élément de type et de la partie names,
 * si c'est un scalaire ; *isFlt, *size : sa sorte. 0 : pas une partie
 * scalaire de la disposition. */
int
TclCompactLeafOff(TclType *et, Tcl_Size nnames, const char *const names[],
	size_t *offPtr, int *isFlt, int *sizePtr)
{
    TclCompactLayout *lay = TclCompactLayoutOf(et);
    TclCompactBuf tmp;
    TclType *t;
    int i;

    if (lay == NULL) {
	return 0;
    }
    memset(&tmp, 0, sizeof(tmp));
    tmp.lay = lay;
    tmp.et = et;
    i = CompactWalkFrom(&tmp, 0, et, nnames, names, &t);
    if (i < 0 || lay->node[i].kind == CN_PROD) {
	return 0;
    }
    *offPtr = lay->node[i].off;
    *isFlt = (lay->node[i].kind == CN_FLT);
    *sizePtr = lay->node[i].size;
    return 1;
}

/* les cases de v, si v est une liste en cases de la disposition lay */
int
TclCompactCellsOf(Tcl_Obj *v, const TclCompactLayout *lay,
	const unsigned char **dataPtr, Tcl_Size *nPtr, size_t *stridePtr)
{
    TclCompactBuf *b;

    if (v == NULL || v->typePtr != &tclCompactListType) {
	return 0;
    }
    b = COMPACT_BUF(v);
    if (b->lay != lay) {
	return 0;
    }
    *dataPtr = b->data;
    *nPtr = b->n;
    *stridePtr = b->stride;
    return 1;
}

/* le nombre de parties scalaires d'un élément de type et, si elles sont
 * toutes des flottants ; -1 sinon */
Tcl_Size
TclCompactFloatLeaves(TclType *et)
{
    TclCompactLayout *lay = TclCompactLayoutOf(et);
    Tcl_Size k = 0;
    int i;

    if (lay == NULL) {
	return -1;
    }
    for (i = 0; i < lay->nnodes; i++) {
	if (lay->node[i].kind == CN_PROD) {
	    continue;
	}
	if (lay->node[i].kind != CN_FLT) {
	    return -1;
	}
	k++;
    }
    return k;
}

/* une valeur du type liste tp (en cases), de n éléments, dont les parties
 * scalaires sont leaves (dans l'ordre de la disposition, élément par
 * élément) ; NULL si l'élément n'est pas fait que de flottants */
Tcl_Obj *
TclCompactNewDoubles(Tcl_Interp *interp, TclType *tp, const double *leaves,
	Tcl_Size n)
{
    TclCompactLayout *lay;
    TclCompactBuf *b;
    Tcl_ObjInternalRep ir;
    Tcl_Obj *v;
    Tcl_Size k, m = 0;
    int i;

    if (tp->kind != TCLT_LIST || tp->elem == NULL
	    || TclCompactFloatLeaves(tp->elem) < 0
	    || (lay = TclCompactLayoutOf(tp->elem)) == NULL) {
	return NULL;
    }
    b = NewCompactBuf(tp->elem, lay, n);
    for (k = 0; k < n; k++) {
	unsigned char *cell = b->data + (size_t) k * lay->size;

	for (i = 0; i < lay->nnodes; i++) {
	    const CNode *nd = &lay->node[i];

	    if (nd->kind == CN_PROD) {
		continue;
	    }
	    if (nd->size == 4) {
		float f = (float) leaves[m++];

		memcpy(cell + nd->off, &f, 4);
	    } else {
		memcpy(cell + nd->off, &leaves[m++], 8);
	    }
	}
    }
    b->n = n;
    b->norm = tp->compactWanted || tp->elem->compactWanted;
    v = Tcl_NewObj();
    ir.twoPtrValue.ptr1 = b;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(v, &tclCompactListType, &ir);
    TclInvalidateStringRep(v);
    return TclNewAnnotatedOwn(v, TclAnnotTypeRefObj(interp, tp, -1));
}

/*
 * L(idx.names...) = value écrit sur place dans la case, quand la partie
 * est un scalaire et que rien d'autre ne voit ces cases : V non partagé,
 * son tampon non plus (ni copie, ni vue vivante). value doit être un nombre
 * nu que le type de la partie accepte, et (sauf type {-compact}) sous sa
 * forme canonique. 1 : écrit (chaîne de V invalidée) ; 0 : rien n'a changé,
 * le chemin ordinaire s'en charge.
 */
int
TclCompactWriteScalar(Tcl_Obj *v, Tcl_Size idx, Tcl_Size nnames,
	const char *const names[], Tcl_Obj *value)
{
    TclCompactBuf *b;
    TclType *t;
    const CNode *nd;
    unsigned char tmp[8];
    int i;

    if (v->typePtr != &tclCompactListType || Tcl_IsShared(v)
	    || TclIsAnnotated(value)) {
	return 0;
    }
    b = COMPACT_BUF(v);
    if (idx < 0 || idx >= b->n
	    || (i = CompactWalk(b, nnames, names, &t)) < 0) {
	return 0;
    }
    nd = &b->lay->node[i];
    if (nd->kind == CN_PROD
	    || TclTypeValidate(NULL, t, value, -1, NULL) != TCL_OK) {
	return 0;
    }
    if (b->refCount > 1) {
	CompactDropCache(v);		/* ses vues tiennent le tampon */
	if (b->refCount > 1) {
	    return 0;
	}
    }
    if (!EncodeScalar(nd, value, tmp, b->norm)) {
	return 0;
    }
    memcpy(b->data + (size_t) idx * b->stride + nd->off, tmp,
	    (size_t) nd->size);
    CompactDropCache(v);
    TclInvalidateStringRep(v);
    return 1;
}

/*
 * type repeat L N valeur (v17t) : une liste L de n fois la valeur, rangée
 * en cases sans liste intermédiaire : la valeur codée une fois, sa case
 * recopiée par blocs qui doublent (un octet : memset). NULL si L n'a pas
 * de forme en cases (ou la valeur ne s'y code pas) : l'appelant fait une
 * liste d'objets.
 */
Tcl_Obj *
TclCompactRepeat(TclType *ltp, Tcl_Obj *value, Tcl_Size n)
{
    TclCompactLayout *lay;
    TclCompactBuf *b;
    Tcl_Obj *v;
    Tcl_ObjInternalRep ir;
    size_t es, done, total;
    int wanted;

    if (ltp == NULL || ltp->kind != TCLT_LIST || ltp->elem == NULL || n <= 0) {
	return NULL;
    }
    /* toujours en cases quand l'élément en a une forme (une création en
     * masse : comme les résultats de type map) */
    wanted = ltp->compactWanted || ltp->elem->compactWanted;
    if ((lay = TclCompactLayoutOf(ltp->elem)) == NULL
	    || (value->typePtr == &tclAnnotatedObjType
		&& TclAnnotNotes(value) != NULL)) {
	return NULL;
    }
    b = NewCompactBuf(ltp->elem, lay, n);
    b->norm = wanted || !compactOn ? 1 : 0;
    if (EncodeNode(lay->node, 0, value, b->data, b->norm) < 0) {
	ReleaseCompactBuf(b);
	return NULL;
    }
    es = (size_t) lay->size;
    total = (size_t) n * es;
    if (es == 1) {
	memset(b->data + 1, b->data[0], total - 1);
    } else {
	for (done = es; done < total; ) {
	    size_t c = (done < total - done) ? done : total - done;

	    memcpy(b->data + done, b->data, c);
	    done += c;
	}
    }
    b->n = n;
    v = Tcl_NewObj();
    ir.twoPtrValue.ptr1 = b;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(v, &tclCompactListType, &ir);
    TclInvalidateStringRep(v);
    return v;
}

/*
 * Recopie l'élément idx (déjà écrit) dans count positions first, first+step...
 * (une tranche remplie d'une même valeur : vérifiée et codée une fois).
 * 1 si fait ; 0 si le tampon n'est pas à v seul (rien n'est écrit).
 */
int
TclCompactFillFrom(Tcl_Obj *v, Tcl_Size idx, Tcl_Size first, Tcl_Size count,
	Tcl_Size step)
{
    TclCompactBuf *b;
    const unsigned char *src;
    size_t es;
    Tcl_Size k, i;

    if (v->typePtr != &tclCompactListType || Tcl_IsShared(v)) {
	return 0;
    }
    b = COMPACT_BUF(v);
    if (b->refCount > 1 || idx < 0 || idx >= b->n || count < 0
	    || (count > 0 && (first < 0 || first >= b->n
		|| first + (count - 1) * step < 0
		|| first + (count - 1) * step >= b->n))) {
	return 0;
    }
    es = (size_t) b->stride;
    src = b->data + (size_t) idx * es;
    if (es == 1) {
	unsigned char c = *src;

	for (k = 0, i = first; k < count; k++, i += step) {
	    b->data[i] = c;
	}
    } else {
	for (k = 0, i = first; k < count; k++, i += step) {
	    if (i != idx) {
		memcpy(b->data + (size_t) i * es, src, es);
	    }
	}
    }
    CompactDropCache(v);
    TclInvalidateStringRep(v);
    return 1;
}

/* Contenu compact (objet neuf) d'une liste list.T, ou NULL. */
Tcl_Obj *
TclCompactFrom(TclType *ltp, Tcl_Obj *content)
{
    TclCompactLayout *lay;
    TclCompactBuf *b;
    Tcl_Obj **ev, *v;
    Tcl_Size n, k;
    Tcl_ObjInternalRep ir;

    int wanted;

    if (ltp == NULL || ltp->kind != TCLT_LIST || ltp->elem == NULL) {
	return NULL;
    }
    /* type def {-compact}L (la liste) ou {-compact}P (son élément) */
    wanted = ltp->compactWanted || ltp->elem->compactWanted;
    if (!(compactOn || wanted) || content->typePtr == &tclCompactListType
	    || (lay = TclCompactLayoutOf(ltp->elem)) == NULL
	    || Tcl_ListObjGetElements(NULL, content, &n, &ev) != TCL_OK) {
	return NULL;
    }
    for (k = 0; k < n; k++) {
	if (k > 0 && ev[k] == ev[k - 1]) {
	    continue;
	}
	if (ev[k]->typePtr == &tclAnnotatedObjType && TclAnnotNotes(ev[k]) != NULL) {
	    return NULL;		/* v17a : un élément noté garde ses notes */
	}
    }
    b = NewCompactBuf(ltp->elem, lay, n);
    b->norm = wanted;
    {
	/* 24/11 : un scalaire qui est le même objet que le précédent
	 * (lrepeat) : sa case recopiée, sans le reconvertir */
	int scalar = (lay->nnodes == 1 && (lay->node[0].kind == CN_INT
		|| lay->node[0].kind == CN_UINT || lay->node[0].kind == CN_FLT));

	size_t es = (size_t) lay->size;

	for (k = 0; k < n; ) {
	    unsigned char *cell = b->data + (size_t) k * es;
	    Tcl_Size r = 1;

	    if (EncodeNode(lay->node, 0, ev[k], cell, b->norm) < 0) {
		ReleaseCompactBuf(b);
		return NULL;
	    }
	    if (scalar) {
		/* la suite du même objet : la case recopiée par blocs qui
		 * doublent (un octet : memset) */
		while (k + r < n && ev[k + r] == ev[k]) {
		    r++;
		}
		if (r > 1) {
		    if (es == 1) {
			memset(cell + 1, cell[0], (size_t) (r - 1));
		    } else {
			size_t done = es, total = (size_t) r * es;

			while (done < total) {
			    size_t c = (done < total - done) ? done
				    : total - done;

			    memcpy(cell + done, cell, c);
			    done += c;
			}
		    }
		}
	    }
	    k += r;
	}
    }
    b->n = n;
    v = Tcl_NewObj();
    ir.twoPtrValue.ptr1 = b;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(v, &tclCompactListType, &ir);
    TclInvalidateStringRep(v);		/* Tcl_NewObj a mis "" */
    if (content->bytes != NULL && !b->norm) {
	Tcl_InitStringRep(v, content->bytes, content->length);	/* EIAS */
    }
    return v;
}

/*
 * Pour les codecs binaires en C (type binary encode / decode) : la
 * disposition à plat des cases d'un type élément (ses scalaires en préordre :
 * décalage, taille, flottant ou non) et l'accès aux cases.
 */
int
TclCompactFlat(TclType *et, size_t *stridePtr, int max, size_t off[],
	int size[], int isFloat[])
{
    TclCompactLayout *lay = TclCompactLayoutOf(et);
    int i, k = 0;

    if (lay == NULL) {
	return -1;
    }
    for (i = 0; i < lay->nnodes; i++) {
	const CNode *nd = &lay->node[i];

	if (nd->kind == CN_PROD) {
	    continue;
	}
	if (k >= max) {
	    return -1;
	}
	off[k] = nd->off;
	size[k] = nd->size;
	isFloat[k] = (nd->kind == CN_FLT);
	k++;
    }
    *stridePtr = lay->size;
    return k;
}

/* v18m : le nombre de feuilles à plat d'un type élément, -1 sans cases */
int
TclCompactLeafCount(TclType *et)
{
    TclCompactLayout *lay = TclCompactLayoutOf(et);
    int i, k = 0;

    if (lay == NULL) {
	return -1;
    }
    for (i = 0; i < lay->nnodes; i++) {
	if (lay->node[i].kind != CN_PROD) {
	    k++;
	}
    }
    return k;
}

/* Les cases de V si V est une liste compacte d'éléments et, sinon NULL. */
const unsigned char *
TclCompactData(Tcl_Obj *v, const TclType *et, Tcl_Size *nPtr)
{
    if (v == NULL || v->typePtr != &tclCompactListType
	    || COMPACT_BUF(v)->et != et) {
	return NULL;
    }
    *nPtr = COMPACT_BUF(v)->n;
    return COMPACT_BUF(v)->data;
}

/*
 * Une liste compacte neuve (refcount 0) de n cases à zéro, à remplir par
 * *dataPtr, pour une liste du type ltp qui serait de toute façon en cases
 * (type ou élément {-compact}, ou forme compacte partout). NULL sinon.
 */
Tcl_Obj *
TclCompactNew(TclType *ltp, Tcl_Size n, unsigned char **dataPtr)
{
    TclCompactLayout *lay;
    TclCompactBuf *b;
    Tcl_Obj *v;
    Tcl_ObjInternalRep ir;
    int wanted;

    if (ltp == NULL || ltp->kind != TCLT_LIST || ltp->elem == NULL || n < 0) {
	return NULL;
    }
    /* toujours en cases quand l'élément en a une forme (une création en
     * masse : comme les résultats de type map) */
    wanted = ltp->compactWanted || ltp->elem->compactWanted;
    if ((lay = TclCompactLayoutOf(ltp->elem)) == NULL) {
	return NULL;
    }
    b = NewCompactBuf(ltp->elem, lay, n);
    b->norm = wanted;
    b->n = n;
    v = Tcl_NewObj();
    ir.twoPtrValue.ptr1 = b;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(v, &tclCompactListType, &ir);
    TclInvalidateStringRep(v);		/* chaîne recalculée depuis les cases */
    *dataPtr = b->data;
    return v;
}

/*
 * 24/11 : vue à pas. Une tranche b(a:b:c) ou une colonne P(*.x) d'une liste
 * en cases de scalaires : la base (comptée), le début, le pas, le nombre et
 * le scalaire lu (genre, taille). Pas de copie ; une valeur Tcl comme une
 * autre (liste abstraite, immuable : la base partagée est copiée avant
 * toute écriture, b->refCount > 1). Lue directement par les commandes de
 * masse (TclCompactScalarInfo) ; ailleurs, élément par élément.
 */
typedef struct CompactView {
    TclCompactBuf *base;
    size_t off;			/* octets depuis base->data */
    size_t stride;
    Tcl_Size n;
    CNode node;			/* le scalaire (off 0) */
    Tcl_Obj *list;		/* les éléments, faits à la demande */
} CompactView;

#define COMPACT_VIEW(o) ((CompactView *) (o)->internalRep.twoPtrValue.ptr1)

static Tcl_Obj *
NewCompactView(TclCompactBuf *b, size_t off, size_t stride, Tcl_Size n,
	const CNode *nd)
{
    CompactView *cv = (CompactView *) Tcl_Alloc(sizeof(CompactView));
    Tcl_Obj *o = Tcl_NewObj();
    Tcl_ObjInternalRep ir;

    cv->base = b;
    b->refCount++;
    cv->off = off;
    cv->stride = stride;
    cv->n = n;
    cv->node = *nd;
    cv->node.off = 0;
    cv->list = NULL;
    ir.twoPtrValue.ptr1 = cv;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(o, &tclCompactViewType, &ir);
    TclInvalidateStringRep(o);
    return o;
}

static void
FreeCompactView(Tcl_Obj *objPtr)
{
    CompactView *cv = COMPACT_VIEW(objPtr);

    if (cv->list != NULL) {
	Tcl_DecrRefCount(cv->list);
    }
    ReleaseCompactBuf(cv->base);
    Tcl_Free(cv);
    objPtr->typePtr = NULL;
}

static void
DupCompactView(Tcl_Obj *srcPtr, Tcl_Obj *dupPtr)
{
    CompactView *cv = COMPACT_VIEW(srcPtr), *nv;
    Tcl_ObjInternalRep ir;

    nv = (CompactView *) Tcl_Alloc(sizeof(CompactView));
    *nv = *cv;
    nv->list = NULL;
    nv->base->refCount++;
    ir.twoPtrValue.ptr1 = nv;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(dupPtr, &tclCompactViewType, &ir);
}

static Tcl_Obj *
CompactViewElem(const CompactView *cv, Tcl_Size i)
{
    return TclCompactDecodeScalar(&cv->node,
	    cv->base->data + cv->off + (size_t) i * cv->stride);
}

static void
UpdateStringOfCompactView(Tcl_Obj *objPtr)
{
    CompactView *cv = COMPACT_VIEW(objPtr);
    Tcl_DString ds;
    Tcl_Size i;

    Tcl_DStringInit(&ds);
    for (i = 0; i < cv->n; i++) {
	Tcl_Obj *e = CompactViewElem(cv, i);

	Tcl_DStringAppendElement(&ds, Tcl_GetString(e));
	TclDiscard(e);
    }
    TclInitStringRep(objPtr, Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
}

static Tcl_Size
CompactViewLength(Tcl_Obj *objPtr)
{
    return COMPACT_VIEW(objPtr)->n;
}

static int
CompactViewIndex(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Size index,
	Tcl_Obj **elemPtr)
{
    CompactView *cv = COMPACT_VIEW(objPtr);

    (void) interp;
    *elemPtr = (index < 0 || index >= cv->n) ? NULL
	    : CompactViewElem(cv, index);
    return TCL_OK;
}

static int
CompactViewGetElements(Tcl_Interp *interp, Tcl_Obj *objPtr,
	Tcl_Size *objcPtr, Tcl_Obj ***objvPtr)
{
    CompactView *cv = COMPACT_VIEW(objPtr);

    if (cv->list == NULL) {
	Tcl_Size i;

	cv->list = Tcl_NewListObj(cv->n, NULL);
	Tcl_IncrRefCount(cv->list);
	for (i = 0; i < cv->n; i++) {
	    Tcl_ListObjAppendElement(NULL, cv->list, CompactViewElem(cv, i));
	}
    }
    return Tcl_ListObjGetElements(interp, cv->list, objcPtr, objvPtr);
}

/* une vue sur V (liste en cases de scalaires, ou vue) : les éléments
 * first, first+step... (count), step >= 1 */
Tcl_Obj *
TclCompactViewNew(Tcl_Obj *v, Tcl_Size first, Tcl_Size step, Tcl_Size count)
{
    if (step < 1 || count < 0 || first < 0) {
	return NULL;
    }
    if (v->typePtr == &tclCompactViewType) {
	CompactView *cv = COMPACT_VIEW(v);

	if (count > 0 && first + (count - 1) * step >= cv->n) {
	    return NULL;
	}
	return NewCompactView(cv->base, cv->off + (size_t) first * cv->stride,
		cv->stride * (size_t) step, count, &cv->node);
    }
    if (v->typePtr == &tclCompactListType) {
	TclCompactBuf *b = COMPACT_BUF(v);
	const CNode *nd = &b->lay->node[0];

	if (nd->kind == CN_PROD
		|| (count > 0 && first + (count - 1) * step >= b->n)) {
	    return NULL;
	}
	return NewCompactView(b, nd->off + (size_t) first * b->stride,
		b->stride * (size_t) step, count, nd);
    }
    return NULL;
}

/* 24/11 : le tampon d'une liste en cases de scalaires, à elle seule, prêt
 * à être écrit (cache des éléments et texte jetés) ; 0 si une vue ou une
 * copie le partage */
int
TclCompactScalarWritable(Tcl_Obj *v)
{
    TclCompactBuf *b;

    if (v->typePtr != &tclCompactListType || Tcl_IsShared(v)) {
	return 0;
    }
    b = COMPACT_BUF(v);
    if (b->lay->node[0].kind == CN_PROD) {
	return 0;
    }
    CompactDropCache(v);
    if (b->refCount > 1) {
	return 0;
    }
    TclInvalidateStringRep(v);
    return 1;
}

int
TclIsCompactView(Tcl_Obj *v)
{
    return v != NULL && v->typePtr == &tclCompactViewType;
}

/*
 * 24/11 : une vue à pas sur une liste d'objets (le « résumé » d'une liste
 * éparpillée) : la liste de base, tenue par une copie privée qui partage son
 * stockage (TclListObjCopy, sans toucher les éléments), un début, un pas et
 * un nombre. Une tranche d'une liste d'objets se fait ainsi en O(1), sans
 * compter ni décompter chaque élément ; les commandes de masse (type map)
 * lisent directement base[début + i * pas]. Ailleurs : élément par élément
 * (lindex, llength), ou la liste faite une fois à la demande. Immuable,
 * comme la vue en cases : le stockage partagé n'est jamais modifié sur
 * place (son compte est > 1).
 */
typedef struct ObjView {
    Tcl_Obj *base;		/* copie privée, stockage partagé */
    Tcl_Size off, stride, n;
    Tcl_Obj *list;		/* les éléments, faits à la demande */
} ObjView;

#define OBJ_VIEW(o) ((ObjView *) (o)->internalRep.twoPtrValue.ptr1)

static Tcl_Obj *const *
ObjViewElems(const ObjView *ov)
{
    Tcl_Size n;
    Tcl_Obj **ev;

    if (TclListObjGetElements(NULL, ov->base, &n, &ev) != TCL_OK) {
	return NULL;			/* (ne se produit pas : une liste) */
    }
    return ev + ov->off;
}

static Tcl_Obj *
NewObjView(Tcl_Obj *base, Tcl_Size off, Tcl_Size stride, Tcl_Size n)
{
    ObjView *ov = (ObjView *) Tcl_Alloc(sizeof(ObjView));
    Tcl_Obj *o = Tcl_NewObj();
    Tcl_ObjInternalRep ir;

    ov->base = base;
    Tcl_IncrRefCount(base);
    ov->off = off;
    ov->stride = stride;
    ov->n = n;
    ov->list = NULL;
    ir.twoPtrValue.ptr1 = ov;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(o, &tclObjViewType, &ir);
    TclInvalidateStringRep(o);
    return o;
}

static void
FreeObjView(Tcl_Obj *objPtr)
{
    ObjView *ov = OBJ_VIEW(objPtr);

    if (ov->list != NULL) {
	Tcl_DecrRefCount(ov->list);
    }
    Tcl_DecrRefCount(ov->base);
    Tcl_Free(ov);
    objPtr->typePtr = NULL;
}

static void
DupObjView(Tcl_Obj *srcPtr, Tcl_Obj *dupPtr)
{
    ObjView *ov = OBJ_VIEW(srcPtr), *nv;
    Tcl_ObjInternalRep ir;

    nv = (ObjView *) Tcl_Alloc(sizeof(ObjView));
    *nv = *ov;
    nv->list = NULL;
    Tcl_IncrRefCount(nv->base);
    ir.twoPtrValue.ptr1 = nv;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(dupPtr, &tclObjViewType, &ir);
}

static void
UpdateStringOfObjView(Tcl_Obj *objPtr)
{
    ObjView *ov = OBJ_VIEW(objPtr);
    Tcl_Obj *const *ev = ObjViewElems(ov);
    Tcl_DString ds;
    Tcl_Size i;

    Tcl_DStringInit(&ds);
    for (i = 0; i < ov->n; i++) {
	Tcl_DStringAppendElement(&ds, Tcl_GetString(ev[i * ov->stride]));
    }
    TclInitStringRep(objPtr, Tcl_DStringValue(&ds), Tcl_DStringLength(&ds));
    Tcl_DStringFree(&ds);
}

static Tcl_Size
ObjViewLength(Tcl_Obj *objPtr)
{
    return OBJ_VIEW(objPtr)->n;
}

static int
ObjViewIndex(Tcl_Interp *interp, Tcl_Obj *objPtr, Tcl_Size index,
	Tcl_Obj **elemPtr)
{
    ObjView *ov = OBJ_VIEW(objPtr);

    (void) interp;
    *elemPtr = (index < 0 || index >= ov->n) ? NULL
	    : ObjViewElems(ov)[index * ov->stride];
    return TCL_OK;
}

static int
ObjViewGetElements(Tcl_Interp *interp, Tcl_Obj *objPtr,
	Tcl_Size *objcPtr, Tcl_Obj ***objvPtr)
{
    ObjView *ov = OBJ_VIEW(objPtr);

    if (ov->list == NULL) {
	Tcl_Obj *const *ev = ObjViewElems(ov);
	Tcl_Obj **sel;
	Tcl_Size i;

	if (ov->stride == 1) {
	    ov->list = Tcl_NewListObj(ov->n, ev);
	} else {
	    sel = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *)
		    * (size_t) (ov->n ? ov->n : 1));
	    for (i = 0; i < ov->n; i++) {
		sel[i] = ev[i * ov->stride];
	    }
	    ov->list = Tcl_NewListObj(ov->n, sel);
	    Tcl_Free(sel);
	}
	Tcl_IncrRefCount(ov->list);
    }
    return Tcl_ListObjGetElements(interp, ov->list, objcPtr, objvPtr);
}

/* une vue sur V (liste d'objets, ou vue d'objets) : les éléments first,
 * first+step... (count), step >= 1 ; NULL sinon */
Tcl_Obj *
TclObjViewNew(Tcl_Obj *v, Tcl_Size first, Tcl_Size step, Tcl_Size count)
{
    Tcl_Obj *base;
    Tcl_Size n;

    if (step < 1 || count < 0 || first < 0) {
	return NULL;
    }
    if (v->typePtr == &tclObjViewType) {
	ObjView *ov = OBJ_VIEW(v);

	if (count > 0 && first + (count - 1) * step >= ov->n) {
	    return NULL;
	}
	return NewObjView(ov->base, ov->off + first * ov->stride,
		ov->stride * step, count);
    }
    if (!TclHasInternalRep(v, &tclListType)) {
	return NULL;
    }
    if (TclListObjLength(NULL, v, &n) != TCL_OK
	    || (count > 0 && first + (count - 1) * step >= n)) {
	return NULL;
    }
    base = TclListObjCopy(NULL, v);
    if (base == NULL) {
	return NULL;
    }
    return NewObjView(base, first, step, count);
}

/* les éléments d'une vue d'objets : *elemsPtr[i * *stridePtr], i < *nPtr ;
 * *basePtr tient le stockage (à garder compté pendant l'usage) */
int
TclObjViewInfo(Tcl_Obj *v, Tcl_Obj **basePtr, Tcl_Obj *const **elemsPtr,
	Tcl_Size *nPtr, Tcl_Size *stridePtr)
{
    ObjView *ov;

    if (v == NULL || v->typePtr != &tclObjViewType) {
	return 0;
    }
    ov = OBJ_VIEW(v);
    *basePtr = ov->base;
    *elemsPtr = ObjViewElems(ov);
    *nPtr = ov->n;
    *stridePtr = ov->stride;
    return *elemsPtr != NULL;
}

int
TclIsObjView(Tcl_Obj *v)
{
    return v != NULL && v->typePtr == &tclObjViewType;
}

/* 23/11 : une liste en cases de scalaires : ses cases, leur pas, le genre
 * (0 entier signé, 1 non signé, 2 flottant) et la taille d'un scalaire. */
int
TclCompactScalarInfo(Tcl_Obj *v, Tcl_Size *nPtr, const unsigned char **dataPtr,
	size_t *stridePtr, int *kindPtr, int *sizePtr)
{
    TclCompactBuf *b;
    const CNode *nd;

    if (v != NULL && v->typePtr == &tclCompactViewType) {
	CompactView *cv = COMPACT_VIEW(v);

	*nPtr = cv->n;
	*dataPtr = cv->base->data + cv->off;
	*stridePtr = cv->stride;
	nd = &cv->node;
	*kindPtr = (nd->kind == CN_INT) ? 0 : (nd->kind == CN_UINT) ? 1 : 2;
	*sizePtr = nd->size;
	return 1;
    }
    if (v == NULL || v->typePtr != &tclCompactListType) {
	return 0;
    }
    b = COMPACT_BUF(v);
    nd = &b->lay->node[0];
    if (nd->kind == CN_PROD) {
	return 0;
    }
    *nPtr = b->n;
    *dataPtr = b->data + nd->off;
    *stridePtr = b->stride;
    *kindPtr = (nd->kind == CN_INT) ? 0 : (nd->kind == CN_UINT) ? 1 : 2;
    *sizePtr = nd->size;
    return 1;
}

/*
 * 23/11 : la colonne du champ F (scalaire) d'une liste en cases de
 * produits : une liste en cases neuve de type LT (list.T du champ), copiée
 * case à case. NULL si ce n'est pas possible ici.
 */
Tcl_Obj *
TclCompactFieldColumn(Tcl_Obj *v, Tcl_Size f, TclType *lt)
{
    TclCompactBuf *b;
    const CNode *root, *nd;
    Tcl_Obj *col;
    unsigned char *dst;
    const unsigned char *src;
    Tcl_Size k, i, n;
    int idx;

    if (v == NULL || v->typePtr != &tclCompactListType || lt == NULL) {
	return NULL;
    }
    b = COMPACT_BUF(v);
    root = &b->lay->node[0];
    if (root->kind != CN_PROD || root->isList || f < 0 || f >= root->nchild) {
	return NULL;
    }
    for (idx = 1, k = 0; k < f; k++) {
	idx += b->lay->node[idx].nsub;
    }
    nd = &b->lay->node[idx];
    if (nd->kind == CN_PROD) {
	return NULL;
    }
    n = b->n;
    if (getenv("TCL_TYPE_NOVIEW") == NULL) {
	/* 24/11 : la colonne est une vue (base, décalage du champ, pas d'un
	 * produit), sans copie */
	(void) lt;
	return NewCompactView(b, nd->off, b->stride, n, nd);
    }
    col = TclCompactNewAlways(lt, n, &dst);
    if (col == NULL) {
	return NULL;
    }
    {
	TclCompactBuf *cb = COMPACT_BUF(col);
	const CNode *cn = &cb->lay->node[0];

	if (cn->kind != nd->kind || cn->size != nd->size) {
	    Tcl_DecrRefCount(col);	/* (compte 0 : libéré) */
	    return NULL;
	}
	src = b->data + nd->off;
	dst = cb->data + cn->off;
	for (i = 0; i < n; i++) {
	    memcpy(dst + (size_t) i * cb->stride,
		    src + (size_t) i * b->stride, (size_t) nd->size);
	}
    }
    return col;
}

/* 23/11 : la même, même quand la forme compacte n'est pas demandée (le
 * résultat de type map : des nombres, en cases d'emblée). */
/*
 * v17w : une copie privée d'une liste en cases (son propre tampon, à
 * écrire sur place), ou NULL si v n'est pas une liste en cases.
 */
Tcl_Obj *
TclCompactClone(Tcl_Obj *v)
{
    return TclCompactCloneEx(v, 1);
}

/* copy = 0 : le tampon neuf n'est pas rempli (l'appelant écrit tout) */
Tcl_Obj *
TclCompactCloneEx(Tcl_Obj *v, int copy)
{
    TclCompactBuf *b, *nb;
    Tcl_Obj *c;
    Tcl_ObjInternalRep ir;
    size_t bytes;

    if (v == NULL || v->typePtr != &tclCompactListType) {
	return NULL;
    }
    b = COMPACT_BUF(v);
    nb = (TclCompactBuf *) Tcl_Alloc(sizeof(TclCompactBuf));
    *nb = *b;
    nb->cap = b->n > 0 ? b->n : 1;
    bytes = (size_t) nb->cap * b->stride;
    nb->data = (unsigned char *) Tcl_Alloc(bytes);
    if (copy) {
	memcpy(nb->data, b->data, (size_t) b->n * b->stride);
    }
    nb->refCount = 1;
    TclTypeHold(nb->et);
    nb->lay->refCount++;
    c = Tcl_NewObj();
    ir.twoPtrValue.ptr1 = nb;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(c, &tclCompactListType, &ir);
    TclInvalidateStringRep(c);
    return c;
}

Tcl_Obj *
TclCompactNewAlways(TclType *ltp, Tcl_Size n, unsigned char **dataPtr)
{
    TclCompactLayout *lay;
    TclCompactBuf *b;
    Tcl_Obj *v;
    Tcl_ObjInternalRep ir;

    if (ltp == NULL || ltp->kind != TCLT_LIST || ltp->elem == NULL || n < 0
	    || (lay = TclCompactLayoutOf(ltp->elem)) == NULL) {
	return NULL;
    }
    b = NewCompactBuf(ltp->elem, lay, n);
    b->norm = 1;
    b->n = n;
    v = Tcl_NewObj();
    ir.twoPtrValue.ptr1 = b;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(v, &tclCompactListType, &ir);
    TclInvalidateStringRep(v);
    *dataPtr = b->data;
    return v;
}

/* Deux dispositions de cases identiques (noms des champs exceptés). */
static int
SameCompactLayout(const TclCompactLayout *a, const TclCompactLayout *b)
{
    int i;

    if (a == b) {
	return 1;
    }
    if (a->nnodes != b->nnodes || a->size != b->size) {
	return 0;
    }
    for (i = 0; i < a->nnodes; i++) {
	if (a->node[i].kind != b->node[i].kind
		|| a->node[i].off != b->node[i].off
		|| (a->node[i].kind == CN_PROD
		    ? (a->node[i].nchild != b->node[i].nchild
			|| a->node[i].isList != b->node[i].isList)
		    : a->node[i].size != b->node[i].size)) {
	    return 0;
	}
    }
    return 1;
}

/*
 * Cast d'une liste vers le type liste target dont les éléments ont une
 * disposition en cases, quand le résultat serait en cases : contenu neuf
 * (refcount 0), ou NULL (le cast ordinaire s'en charge). Une source déjà en
 * cases de même disposition (list.point vers list.pointC) est copiée d'un
 * bloc ; sinon les éléments sont écrits directement dans les cases
 * (TclCompactFrom), sans objet intermédiaire.
 */
Tcl_Obj *
TclCompactCast(TclType *target, Tcl_Obj *content)
{
    TclCompactLayout *tl;
    TclCompactBuf *sb, *b;
    Tcl_Obj *v;
    Tcl_ObjInternalRep ir;
    int wanted;

    if (target == NULL || target->kind != TCLT_LIST || target->elem == NULL) {
	return NULL;
    }
    wanted = target->compactWanted || target->elem->compactWanted;
    if (!(compactOn || wanted)
	    || (tl = TclCompactLayoutOf(target->elem)) == NULL) {
	return NULL;
    }
    if (content->typePtr != &tclCompactListType) {
	return TclCompactFrom(target, content);
    }
    sb = COMPACT_BUF(content);
    if (!SameCompactLayout(sb->lay, tl)
	    || (target->arity >= 0 && sb->n != target->arity)) {
	return NULL;
    }
    b = NewCompactBuf(target->elem, tl, sb->n);
    memcpy(b->data, sb->data, (size_t) sb->n * tl->size);
    b->n = sb->n;
    b->norm = wanted;
    v = Tcl_NewObj();
    ir.twoPtrValue.ptr1 = b;
    ir.twoPtrValue.ptr2 = NULL;
    Tcl_StoreInternalRep(v, &tclCompactListType, &ir);
    TclInvalidateStringRep(v);		/* chaîne recalculée depuis les cases */
    return v;
}

/*
 * tcl::unsupported::compact          -> on | off
 * tcl::unsupported::compact on|off
 * tcl::unsupported::compact info V   -> {} ou {n N stride S elem T}
 * tcl::unsupported::compact layout T -> {size S align A fields {{chemin
 *                                       genre octets décalage} ...}}
 */
static void
LayoutFields(const CNode *nodes, int *ip, Tcl_DString *path, Tcl_Obj *out)
{
    const CNode *nd = &nodes[(*ip)++];
    Tcl_Size mark = Tcl_DStringLength(path);
    int k;

    if (nd->name != NULL || nd->index >= 0) {
	char num[TCL_INTEGER_SPACE];

	if (mark > 0) {
	    Tcl_DStringAppend(path, ".", 1);
	}
	if (nd->name != NULL) {
	    Tcl_DStringAppend(path, nd->name, TCL_AUTO_LENGTH);
	} else {
	    snprintf(num, sizeof(num), "%d", nd->index);
	    Tcl_DStringAppend(path, num, TCL_AUTO_LENGTH);
	}
    }
    if (nd->kind == CN_PROD) {
	for (k = 0; k < nd->nchild; k++) {
	    LayoutFields(nodes, ip, path, out);
	}
    } else {
	Tcl_Obj *f[4];
	static const char *const kinds[] = {"", "int", "uint", "float"};

	f[0] = Tcl_NewStringObj(Tcl_DStringValue(path), Tcl_DStringLength(path));
	f[1] = Tcl_NewStringObj(kinds[nd->kind], TCL_AUTO_LENGTH);
	f[2] = Tcl_NewIntObj(nd->size);
	f[3] = Tcl_NewWideIntObj((Tcl_WideInt) nd->off);
	Tcl_ListObjAppendElement(NULL, out, Tcl_NewListObj(4, f));
    }
    Tcl_DStringSetLength(path, mark);
}

static int
CompactObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    const char *sub;

    (void) clientData;
    if (objc == 1) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj(compactOn ? "on" : "off", -1));
	return TCL_OK;
    }
    sub = Tcl_GetString(objv[1]);
    if (objc == 2 && (strcmp(sub, "on") == 0 || strcmp(sub, "off") == 0)) {
	compactOn = (sub[1] == 'n');
	Tcl_SetObjResult(interp, objv[1]);
	return TCL_OK;
    }
    if (objc == 3 && strcmp(sub, "info") == 0) {
	Tcl_Obj *v = objv[2], *r;
	TclCompactBuf *b;

	if (TclIsAnnotated(v)) {
	    v = (Tcl_Obj *) v->internalRep.twoPtrValue.ptr1;
	}
	if (v->typePtr != &tclCompactListType) {
	    Tcl_ResetResult(interp);
	    return TCL_OK;
	}
	b = COMPACT_BUF(v);
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("n", 1));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewWideIntObj(b->n));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("stride", 6));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewWideIntObj((Tcl_WideInt) b->stride));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("elem", 4));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(b->elemType, -1));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("shared", 6));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewWideIntObj((Tcl_WideInt) b->refCount));
	Tcl_SetObjResult(interp, r);
	return TCL_OK;
    }
    if (objc == 3 && strcmp(sub, "layout") == 0) {
	Tcl_Size tl;
	const char *tt = Tcl_GetStringFromObj(objv[2], &tl);
	TclType *tp = TclTypeParse(interp, tt, tl);
	TclCompactLayout *lay;
	Tcl_Obj *r, *fields;
	Tcl_DString path;
	int i = 0;

	if (tp == NULL) {
	    return TCL_ERROR;
	}
	if ((lay = TclCompactLayoutOf(tp)) == NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("%s has no compact layout: "
		    "only fixed-size scalars (int(s,n), int(u,n) with n = 8, 16, "
		    "32 or 64, double, double(32|64)), products of them and "
		    "fixed-size lists list(n) of them (at most 4096 parts per "
		    "element)",
		    tp->name));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "COMPACT", (char *) NULL);
	    return TCL_ERROR;
	}
	fields = Tcl_NewListObj(0, NULL);
	Tcl_DStringInit(&path);
	LayoutFields(lay->node, &i, &path, fields);
	Tcl_DStringFree(&path);
	r = Tcl_NewListObj(0, NULL);
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("size", 4));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewWideIntObj((Tcl_WideInt) lay->size));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("align", 5));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewWideIntObj((Tcl_WideInt) lay->align));
	Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("fields", 6));
	Tcl_ListObjAppendElement(NULL, r, fields);
	Tcl_SetObjResult(interp, r);
	return TCL_OK;
    }
    if ((objc == 4 || objc == 5) && strcmp(sub, "cells") == 0) {
	/*
	 * cells TYPE BYTES ?STRIDE? : une valeur du type liste TYPE dont les
	 * cases sont les octets donnés (un tableau de struct écrit par C,
	 * Tcl_AnnotatedCreateCells). Toujours en cases ; seuls les scalaires
	 * sont copiés (le remplissage reste à zéro).
	 */
	Tcl_Size tl, len, n, k;
	const char *tt = Tcl_GetStringFromObj(objv[2], &tl);
	TclType *tp = TclTypeParse(interp, tt, tl);
	TclCompactLayout *lay;
	TclCompactBuf *b;
	const unsigned char *bytes;
	Tcl_Obj *v;
	Tcl_ObjInternalRep ir;
	Tcl_WideInt stride;
	int i;

	if (tp == NULL) {
	    return TCL_ERROR;
	}
	if (tp->kind != TCLT_LIST || tp->elem == NULL
		|| (lay = TclCompactLayoutOf(tp->elem)) == NULL) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("%s is not a list whose "
		    "elements have a compact layout", tp->name));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "COMPACT", (char *) NULL);
	    return TCL_ERROR;
	}
	if (objc == 5) {
	    if (Tcl_GetWideIntFromObj(interp, objv[4], &stride) != TCL_OK) {
		return TCL_ERROR;
	    }
	    if ((size_t) stride != lay->size) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("stride %" TCL_LL_MODIFIER
			"d does not match the cells of %s (%" TCL_Z_MODIFIER
			"u bytes)", (long long) stride, tp->elem->name,
			lay->size));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "COMPACT", (char *) NULL);
		return TCL_ERROR;
	    }
	}
	bytes = Tcl_GetBytesFromObj(interp, objv[3], &len);
	if (bytes == NULL) {
	    return TCL_ERROR;
	}
	if ((size_t) len % lay->size != 0) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("%" TCL_SIZE_MODIFIER
		    "d bytes is not a whole number of %s cells (%"
		    TCL_Z_MODIFIER "u bytes)", len, tp->elem->name, lay->size));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "COMPACT", (char *) NULL);
	    return TCL_ERROR;
	}
	n = (Tcl_Size) ((size_t) len / lay->size);
	if (TclTypeListLenCheck(interp, tp, n) != TCL_OK) {
	    return TCL_ERROR;
	}
	b = NewCompactBuf(tp->elem, lay, n);
	for (k = 0; k < n; k++) {
	    size_t base = (size_t) k * lay->size;

	    for (i = 0; i < lay->nnodes; i++) {
		const CNode *nd = &lay->node[i];

		if (nd->kind != CN_PROD) {
		    memcpy(b->data + base + nd->off, bytes + base + nd->off,
			    (size_t) nd->size);
		}
	    }
	}
	b->n = n;
	b->norm = tp->compactWanted || tp->elem->compactWanted;
	v = Tcl_NewObj();
	ir.twoPtrValue.ptr1 = b;
	ir.twoPtrValue.ptr2 = NULL;
	Tcl_StoreInternalRep(v, &tclCompactListType, &ir);
	TclInvalidateStringRep(v);
	Tcl_SetObjResult(interp, TclNewAnnotatedOwn(v,
		TclAnnotTypeRefObj(interp, tp, -1)));
	return TCL_OK;
    }
    Tcl_WrongNumArgs(interp, 1, objv,
	    "?on|off? | info value | layout type | cells type bytes ?stride?");
    return TCL_ERROR;
}

void
TclCompactInit(Tcl_Interp *interp)
{
    const char *env = getenv("TCL_TYPES_COMPACT");

    if (env != NULL && env[0] == '1') {
	compactOn = 1;			/* pour passer les tests en forme compacte */
    }
    Tcl_RegisterObjType(&tclCompactListType);
    Tcl_RegisterObjType(&tclCompactElemType);
    Tcl_RegisterObjType(&tclAnnotatedObjType);	/* pour tclCompact.h */
    Tcl_CreateObjCommand2(interp, "::tcl::unsupported::compact", CompactObjCmd,
	    NULL, NULL);
}

/*
 * 23/11 : foreach sur une liste en cases d'éléments scalaires. La boucle
 * parcourt les cases sans faire la liste de leurs objets (avant : un objet
 * par élément, gardé à côté des cases). CUR est la valeur que tient la
 * variable de boucle : si elle seule la tient, l'élément INDEX y est écrit
 * (aucun objet neuf) ; rend 1. Sinon 0 : le chemin ordinaire (CompactIndex,
 * un objet neuf).
 */
int
TclCompactScalarList(Tcl_Obj *v)
{
    return v->typePtr == &tclCompactListType
	    && COMPACT_BUF(v)->lay->node[0].kind != CN_PROD;
}

int
TclCompactIndexInto(Tcl_Obj *v, Tcl_Size index, Tcl_Obj *cur)
{
    TclCompactBuf *b;
    const CNode *nd;
    const unsigned char *p;

    Tcl_Obj *wrap = NULL;

    if (cur == NULL || Tcl_IsShared(cur)) {
	return 0;
    }
    if (v->typePtr == &tclAnnotatedObjType) {
	/* éléments typés : la valeur typée et son contenu, tous deux à la
	 * seule variable, du type des éléments */
	Tcl_Obj *inner, *ct;
	TclType *lt = TclAnnotFastListType(v, &inner);

	if (lt == NULL || inner->typePtr != &tclCompactListType
		|| cur->typePtr != &tclAnnotatedObjType) {
	    return 0;
	}
	ct = (Tcl_Obj *) cur->internalRep.twoPtrValue.ptr2;
	if (ct->typePtr != &tclTypeRefObjType
		|| (TclType *) ct->internalRep.twoPtrValue.ptr1 != lt->elem
		|| ct->internalRep.twoPtrValue.ptr2 != NULL
		|| Tcl_IsShared((Tcl_Obj *) cur->internalRep.twoPtrValue.ptr1)) {
	    return 0;
	}
	wrap = cur;
	cur = (Tcl_Obj *) cur->internalRep.twoPtrValue.ptr1;
	v = inner;
    } else if (v->typePtr != &tclCompactListType
	    || cur->typePtr == &tclAnnotatedObjType) {
	return 0;
    }
    b = COMPACT_BUF(v);
    nd = &b->lay->node[0];
    if (index < 0 || index >= b->n || nd->kind == CN_PROD) {
	return 0;
    }
    p = b->data + (size_t) index * b->stride + nd->off;
    switch (nd->kind) {
    case CN_FLT:
	if (nd->size == 4) {
	    float f;

	    memcpy(&f, p, 4);
	    Tcl_SetDoubleObj(cur, (double) f);
	} else {
	    double d;

	    memcpy(&d, p, 8);
	    Tcl_SetDoubleObj(cur, d);
	}
	break;
    case CN_INT:
	switch (nd->size) {
	case 1: { int8_t x; memcpy(&x, p, 1); Tcl_SetWideIntObj(cur, x); break; }
	case 2: { int16_t x; memcpy(&x, p, 2); Tcl_SetWideIntObj(cur, x); break; }
	case 4: { int32_t x; memcpy(&x, p, 4); Tcl_SetWideIntObj(cur, x); break; }
	default: { int64_t x; memcpy(&x, p, 8); Tcl_SetWideIntObj(cur, x); }
	}
	break;
    default:
	switch (nd->size) {
	case 1: { uint8_t x; memcpy(&x, p, 1); Tcl_SetWideIntObj(cur, x); break; }
	case 2: { uint16_t x; memcpy(&x, p, 2); Tcl_SetWideIntObj(cur, x); break; }
	case 4: { uint32_t x; memcpy(&x, p, 4); Tcl_SetWideIntObj(cur, x); break; }
	default: {
	    uint64_t x;

	    memcpy(&x, p, 8);
	    if (x > (uint64_t) WIDE_MAX) {
		return 0;
	    }
	    Tcl_SetWideIntObj(cur, (Tcl_WideInt) x);
	}
	}
    }
    if (wrap != NULL) {
	TclInvalidateStringRep(wrap);
    }
    return 1;
}
