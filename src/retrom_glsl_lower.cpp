/* Copyright (C) 2026 Retrom Project
 *
 * This software is provided 'as-is', without any express or implied
 * warranty.  In no event will the authors be held liable for any damages
 * arising from the use of this software.
 */

#include "retrom_glsl_lower.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "libraries/glslang/glslang/Include/ConstantUnion.h"
#include "libraries/glslang/glslang/Include/Types.h"
#include "libraries/glslang/glslang/Include/intermediate.h"
#include "libraries/glslang/glslang/MachineIndependent/localintermediate.h"

namespace love
{
namespace graphics
{

namespace
{

using namespace glslang;

static bool isEssl300ReservedKeyword(const std::string &name)
{
	static const std::unordered_set<std::string> kReserved = {
		"active", "asm", "atomic_uint", "buffer", "cast", "class",
		"coherent", "common", "enum", "external", "filter", "fixed",
		"fvec2", "fvec3", "fvec4", "goto", "half", "hvec2", "hvec3",
		"hvec4", "inline", "input", "interface", "long", "namespace",
		"noinline", "output", "partition", "patch", "precise", "public",
		"readonly", "resource", "restrict", "sample", "sampler2DRect",
		"sampler2DRectShadow", "sampler3DRect", "shared", "short",
		"sizeof", "static", "subroutine", "superp", "template", "this",
		"typedef", "union", "unsigned", "using", "volatile", "writeonly",
	};
	return kReserved.count(name) != 0;
}

static bool isEssl300BuiltinFunction(const std::string &name)
{
	static const std::unordered_set<std::string> kBuiltins = {
		"abs", "acos", "acosh", "all", "any", "asin", "asinh", "atan",
		"atanh", "ceil", "clamp", "cos", "cosh", "cross", "degrees",
		"determinant", "dFdx", "dFdy", "distance", "dot", "equal", "exp",
		"exp2", "faceforward", "floatBitsToInt", "floatBitsToUint",
		"floor", "fract", "fwidth", "greaterThan", "greaterThanEqual",
		"intBitsToFloat", "inverse", "inversesqrt", "isinf", "isnan",
		"length", "lessThan", "lessThanEqual", "log", "log2",
		"matrixCompMult", "max", "min", "mix", "mod", "modf", "normalize",
		"not", "notEqual", "outerProduct", "packHalf2x16",
		"packSnorm2x16", "packUnorm2x16", "pow", "radians", "reflect",
		"refract", "round", "roundEven", "sign", "sin", "sinh",
		"smoothstep", "sqrt", "step", "tan", "tanh", "texelFetch",
		"texelFetchOffset", "texture", "textureGrad", "textureGradOffset",
		"textureLod", "textureLodOffset", "textureOffset", "textureProj",
		"textureProjGrad", "textureProjGradOffset", "textureProjLod",
		"textureProjLodOffset", "textureProjOffset", "textureSize",
		"transpose", "trunc", "uintBitsToFloat", "unpackHalf2x16",
		"unpackSnorm2x16", "unpackUnorm2x16",
	};
	return kBuiltins.count(name) != 0;
}

static std::string sanitizeEsslName(const std::string &raw)
{
	if (isEssl300ReservedKeyword(raw))
		return "retrom_kw_" + raw;
	return raw;
}

static std::string stripFunctionSignature(const TString &mangled)
{
	std::string s(mangled.c_str());
	size_t paren = s.find('(');
	if (paren != std::string::npos)
		s.resize(paren);
	return s;
}

static std::string sanitizeIdentifier(const std::string &raw)
{
	std::string out;
	out.reserve(raw.size() + 4);
	for (char c : raw)
	{
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		    (c >= '0' && c <= '9') || c == '_')
			out.push_back(c);
		else
			out.push_back('_');
	}
	if (out.empty() || (out[0] >= '0' && out[0] <= '9'))
		out.insert(out.begin(), 'v');
	/* Avoid GLSL reserved prefix "__" or "gl_" for generated locals. */
	if (out.compare(0, 3, "gl_") == 0)
		out = "r_" + out;
	if (out.find("__") != std::string::npos)
	{
		std::string cleaned;
		cleaned.reserve(out.size());
		for (size_t i = 0; i < out.size(); ++i)
		{
			if (out[i] == '_' && i + 1 < out.size() && out[i + 1] == '_')
				cleaned.push_back('u');
			else
				cleaned.push_back(out[i]);
		}
		out = std::move(cleaned);
	}
	return out;
}

static bool isBuiltinName(const std::string &name)
{
	return name.compare(0, 3, "gl_") == 0;
}

static bool isLinkableOrGlobalStorage(TStorageQualifier st)
{
	switch (st)
	{
	case EvqUniform:
	case EvqVaryingIn:
	case EvqVaryingOut:
	case EvqGlobal:
	case EvqPosition:
	case EvqPointSize:
	case EvqFragCoord:
	case EvqPointCoord:
	case EvqFace:
	case EvqVertexId:
	case EvqInstanceId:
	case EvqFragColor:
	case EvqFragDepth:
		return true;
	default:
		return false;
	}
}

static std::string formatFloatLiteral(double v)
{
	if (!std::isfinite(v))
		return "0.0";
	if (v == 0.0)
		return "0.0";

	char buf[64];
	std::snprintf(buf, sizeof(buf), "%.9g", v);
	std::string s(buf);
	if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find('E') == std::string::npos)
		s += ".0";
	return s;
}

static std::string emitSamplerTypeName(const TSampler &sampler)
{
	std::string prefix;
	if (sampler.type == EbtInt)
		prefix = "i";
	else if (sampler.type == EbtUint)
		prefix = "u";

	std::string base = "sampler";
	switch (sampler.dim)
	{
	case Esd1D: base += "2D"; break; /* ESSL 3.00 has no sampler1D */
	case Esd2D: base += "2D"; break;
	case Esd3D: base += "3D"; break;
	case EsdCube: base += "Cube"; break;
	case EsdRect: base += "2D"; break;
	default: base += "2D"; break;
	}
	if (sampler.arrayed)
		base += "Array";
	if (sampler.shadow)
		base += "Shadow";
	return prefix + base;
}

static std::string emitTypeName(const TType &t)
{
	if (t.isStruct())
		return sanitizeEsslName(t.getTypeName().c_str());

	if (t.getBasicType() == EbtSampler)
		return emitSamplerTypeName(t.getSampler());

	if (t.isMatrix())
	{
		int c = t.getMatrixCols();
		int r = t.getMatrixRows();
		if (c == r)
			return "mat" + std::to_string(c);
		return "mat" + std::to_string(c) + "x" + std::to_string(r);
	}

	TBasicType bt = t.getBasicType();
	if (t.isVector())
	{
		int n = t.getVectorSize();
		switch (bt)
		{
		case EbtFloat:
		case EbtDouble:
		case EbtFloat16:
			return "vec" + std::to_string(n);
		case EbtInt:
		case EbtInt8:
		case EbtInt16:
		case EbtInt64:
			return "ivec" + std::to_string(n);
		case EbtUint:
		case EbtUint8:
		case EbtUint16:
		case EbtUint64:
			return "uvec" + std::to_string(n);
		case EbtBool:
			return "bvec" + std::to_string(n);
		default:
			return "vec" + std::to_string(n);
		}
	}

	switch (bt)
	{
	case EbtVoid: return "void";
	case EbtFloat:
	case EbtDouble:
	case EbtFloat16:
		return "float";
	case EbtInt:
	case EbtInt8:
	case EbtInt16:
	case EbtInt64:
		return "int";
	case EbtUint:
	case EbtUint8:
	case EbtUint16:
	case EbtUint64:
		return "uint";
	case EbtBool:
		return "bool";
	default:
		return "float";
	}
}

static std::string emitArrayDims(const TType &t)
{
	if (!t.isArray() || t.getArraySizes() == nullptr)
		return "";
	const TArraySizes *sizes = t.getArraySizes();
	std::string out;
	for (int i = 0; i < sizes->getNumDims(); ++i)
	{
		int dim = sizes->getDimSize(i);
		if (dim > 0)
			out += "[" + std::to_string(dim) + "]";
		else
			out += "[]";
	}
	return out;
}

static std::string emitPrecisionQualifier(TPrecisionQualifier pq)
{
	switch (pq)
	{
	case EpqLow: return "lowp ";
	case EpqMedium: return "mediump ";
	case EpqHigh: return "highp ";
	default: return "";
	}
}

static std::string emitConstValue(const TType &t, const TConstUnionArray &arr, int &offset)
{
	if (t.isArray())
	{
		TType elemType;
		elemType.shallowCopy(t);
		elemType.clearArraySizes();
		/* Handle 1D/multi-D arrays by stripping outermost dim. */
		int dim = t.getOuterArraySize();
		if (t.getArraySizes()->getNumDims() > 1)
		{
			TArraySizes *sub = new TArraySizes();
			for (int d = 1; d < t.getArraySizes()->getNumDims(); ++d)
				sub->addInnerSize(t.getArraySizes()->getDimSize(d));
			elemType.transferArraySizes(sub);
		}
		std::string s = emitTypeName(t) + emitArrayDims(t) + "(";
		for (int i = 0; i < dim; ++i)
		{
			if (i > 0) s += ", ";
			s += emitConstValue(elemType, arr, offset);
		}
		s += ")";
		return s;
	}

	if (t.isStruct())
	{
		const TTypeList *members = t.getStruct();
		std::string s = emitTypeName(t) + "(";
		for (size_t i = 0; i < members->size(); ++i)
		{
			if (i > 0) s += ", ";
			s += emitConstValue(*(*members)[i].type, arr, offset);
		}
		s += ")";
		return s;
	}

	int comps = t.computeNumComponents();
	if (comps <= 1)
	{
		if (offset >= arr.size())
			return "0";
		const TConstUnion &cu = arr[offset++];
		switch (t.getBasicType())
		{
		case EbtFloat:
		case EbtDouble:
		case EbtFloat16:
			return formatFloatLiteral(cu.getDConst());
		case EbtInt:
		case EbtInt8:
		case EbtInt16:
		case EbtInt64:
			return std::to_string(cu.getIConst());
		case EbtUint:
		case EbtUint8:
		case EbtUint16:
		case EbtUint64:
			return std::to_string(cu.getUConst()) + "u";
		case EbtBool:
			return cu.getBConst() ? "true" : "false";
		default:
			return "0";
		}
	}

	std::string s = emitTypeName(t) + "(";
	for (int i = 0; i < comps; ++i)
	{
		if (i > 0) s += ", ";
		if (offset >= arr.size())
		{
			switch (t.getBasicType())
			{
			case EbtInt:
			case EbtInt8:
			case EbtInt16:
			case EbtInt64:
				s += "0";
				break;
			case EbtUint:
			case EbtUint8:
			case EbtUint16:
			case EbtUint64:
				s += "0u";
				break;
			case EbtBool:
				s += "false";
				break;
			default:
				s += "0.0";
				break;
			}
			continue;
		}
		const TConstUnion &cu = arr[offset++];
		switch (t.getBasicType())
		{
		case EbtFloat:
		case EbtDouble:
		case EbtFloat16:
			s += formatFloatLiteral(cu.getDConst());
			break;
		case EbtInt:
		case EbtInt8:
		case EbtInt16:
		case EbtInt64:
			s += std::to_string(cu.getIConst());
			break;
		case EbtUint:
		case EbtUint8:
		case EbtUint16:
		case EbtUint64:
			s += std::to_string(cu.getUConst()) + "u";
			break;
		case EbtBool:
			s += cu.getBConst() ? "true" : "false";
			break;
		default:
			s += "0";
			break;
		}
	}
	s += ")";
	return s;
}

static bool extractUniformDefault(const TIntermSymbol *sym, RetromUniformDefault &out)
{
	if (!sym || sym->getConstArray().empty())
		return false;

	const TType &t = sym->getType();
	if (t.isStruct() || t.getBasicType() == EbtSampler)
		return false;

	const TConstUnionArray &arr = sym->getConstArray();
	int total = t.computeNumComponents();
	if (total <= 0 || arr.size() < total)
		return false;

	out = RetromUniformDefault();
	out.name = sym->getName().c_str();
	out.count = t.isArray() ? t.getCumulativeArraySize() : 1;
	out.components = total / std::max(1, out.count);

	switch (t.getBasicType())
	{
	case EbtFloat:
	case EbtDouble:
	case EbtFloat16:
		out.baseType = RetromUniformDefault::TYPE_FLOAT;
		out.floats.resize(static_cast<size_t>(total));
		for (int i = 0; i < total; ++i)
			out.floats[static_cast<size_t>(i)] = static_cast<float>(arr[i].getDConst());
		return true;
	case EbtInt:
	case EbtInt8:
	case EbtInt16:
	case EbtInt64:
		out.baseType = RetromUniformDefault::TYPE_INT;
		out.ints.resize(static_cast<size_t>(total));
		for (int i = 0; i < total; ++i)
			out.ints[static_cast<size_t>(i)] = static_cast<int32_t>(arr[i].getIConst());
		return true;
	case EbtUint:
	case EbtUint8:
	case EbtUint16:
	case EbtUint64:
		out.baseType = RetromUniformDefault::TYPE_UINT;
		out.uints.resize(static_cast<size_t>(total));
		for (int i = 0; i < total; ++i)
			out.uints[static_cast<size_t>(i)] = static_cast<uint32_t>(arr[i].getUConst());
		return true;
	case EbtBool:
		out.baseType = RetromUniformDefault::TYPE_BOOL;
		out.ints.resize(static_cast<size_t>(total));
		for (int i = 0; i < total; ++i)
			out.ints[static_cast<size_t>(i)] = arr[i].getBConst() ? 1 : 0;
		return true;
	default:
		return false;
	}
}

class StructCollector : public TIntermTraverser
{
public:
	std::vector<const TType *> orderedStructs;
	std::unordered_set<std::string> seen;

	void registerType(const TType &t)
	{
		if (!t.isStruct() || t.getBasicType() == EbtBlock)
			return;
		std::string name(t.getTypeName().c_str());
		if (name.empty() || isBuiltinName(name) || seen.count(name))
			return;
		const TTypeList *members = t.getStruct();
		if (members)
		{
			for (size_t i = 0; i < members->size(); ++i)
				registerType(*(*members)[i].type);
		}
		if (!seen.count(name))
		{
			seen.insert(name);
			orderedStructs.push_back(&t);
		}
	}

	void visitSymbol(TIntermSymbol *node) override
	{
		registerType(node->getType());
	}

	bool visitAggregate(TVisit, TIntermAggregate *node) override
	{
		registerType(node->getType());
		return true;
	}
};

class LocalCollector : public TIntermTraverser
{
public:
	const std::unordered_set<int> &globalIds;
	const std::unordered_set<int> &paramIds;
	std::vector<const TIntermSymbol *> locals;
	std::unordered_set<int> seenLocalIds;

	LocalCollector(const std::unordered_set<int> &globals, const std::unordered_set<int> &params)
		: globalIds(globals), paramIds(params) {}

	void visitSymbol(TIntermSymbol *node) override
	{
		int id = node->getId();
		std::string name(node->getName().c_str());
		if (isBuiltinName(name) || node->getType().getBasicType() == EbtBlock)
			return;
		if (globalIds.count(id) || paramIds.count(id) || seenLocalIds.count(id))
			return;
		TStorageQualifier st = node->getQualifier().storage;
		if (isLinkableOrGlobalStorage(st))
			return;
		if (st == EvqIn || st == EvqOut || st == EvqInOut || st == EvqConstReadOnly)
			return;
		seenLocalIds.insert(id);
		locals.push_back(node);
	}
};

class RetromGlslEmitter
{
public:
	EShLanguage stage;
	const TBuiltInResource *resources = nullptr;
	const std::unordered_map<std::string, std::string> *uniformGlToOrig = nullptr;
	std::ostringstream out;
	std::vector<RetromUniformDefault> uniformDefaults;
	std::unordered_set<int> globalIds;
	std::unordered_map<int, std::string> symbolNames;
	bool failed = false;
	std::string failReason;

	explicit RetromGlslEmitter(
		EShLanguage s,
		const TBuiltInResource *res,
		const std::unordered_map<std::string, std::string> *renames)
		: stage(s), resources(res), uniformGlToOrig(renames) {}

	std::string nameForSymbol(const TIntermSymbol *sym)
	{
		std::string raw(sym->getName().c_str());
		if (isBuiltinName(raw))
			return raw;
		int id = sym->getId();
		auto it = symbolNames.find(id);
		if (it != symbolNames.end())
			return it->second;
		if (globalIds.count(id) || isLinkableOrGlobalStorage(sym->getQualifier().storage))
		{
			std::string safe = sanitizeEsslName(raw);
			symbolNames[id] = safe;
			return safe;
		}
		std::string clean = sanitizeIdentifier(raw) + "_" + std::to_string(id);
		symbolNames[id] = clean;
		return clean;
	}

	void indent(int level)
	{
		for (int i = 0; i < level; ++i)
			out << "  ";
	}

	void emitStructs(TIntermNode *root)
	{
		StructCollector sc;
		root->traverse(&sc);
		for (const TType *st : sc.orderedStructs)
		{
			out << "struct " << sanitizeEsslName(st->getTypeName().c_str()) << " {\n";
			const TTypeList *members = st->getStruct();
			if (members)
			{
				for (size_t i = 0; i < members->size(); ++i)
				{
					const TType *mt = (*members)[i].type;
					out << "  " << emitTypeName(*mt) << " " << sanitizeEsslName(mt->getFieldName().c_str())
					    << emitArrayDims(*mt) << ";\n";
				}
			}
			out << "};\n\n";
		}
	}

	void emitLinkerObjects(TIntermAggregate *linker)
	{
		std::unordered_set<std::string> emittedNames;
		for (TIntermNode *child : linker->getSequence())
		{
			TIntermSymbol *sym = child->getAsSymbolNode();
			if (!sym)
				continue;

			std::string rawName(sym->getName().c_str());
			if (rawName.empty() || isBuiltinName(rawName) || sym->getType().getBasicType() == EbtBlock)
				continue;

			std::string name = sanitizeEsslName(rawName);
			globalIds.insert(sym->getId());
			symbolNames[sym->getId()] = name;

			if (emittedNames.count(name))
				continue;
			emittedNames.insert(name);

			const TType &t = sym->getType();
			const TQualifier &q = t.getQualifier();

			if (q.storage == EvqUniform)
			{
				RetromUniformDefault udef;
				if (extractUniformDefault(sym, udef))
				{
					if (uniformGlToOrig)
					{
						auto rit = uniformGlToOrig->find(udef.name);
						if (rit != uniformGlToOrig->end())
							udef.name = rit->second;
					}
					uniformDefaults.push_back(std::move(udef));
				}

				std::string prec = emitPrecisionQualifier(q.precision);
				if (prec.empty() && t.getBasicType() != EbtSampler && t.getBasicType() != EbtBool && !t.isStruct())
					prec = "highp ";
				out << "uniform " << prec << emitTypeName(t) << " " << name << emitArrayDims(t) << ";\n";
			}
			else if (q.storage == EvqVaryingIn)
			{
				if (q.hasLocation())
					out << "layout(location = " << q.layoutLocation << ") ";
				if (q.flat)
					out << "flat ";
				if (q.centroid)
					out << "centroid ";
				out << "in " << emitPrecisionQualifier(q.precision) << emitTypeName(t) << " " << name
				    << emitArrayDims(t) << ";\n";
			}
			else if (q.storage == EvqVaryingOut)
			{
				if (q.hasLocation())
					out << "layout(location = " << q.layoutLocation << ") ";
				if (q.flat)
					out << "flat ";
				if (q.centroid)
					out << "centroid ";
				std::string dims = emitArrayDims(t);
				if (stage == EShLangFragment && t.isArray())
				{
					if (name == "love_Canvases" && q.hasLocation() && q.layoutLocation == 0)
					{
						dims = "[gl_MaxDrawBuffers]";
					}
					else if (resources && q.hasLocation() && t.getArraySizes() &&
					         t.getArraySizes()->getNumDims() == 1)
					{
						int maxAllowed = std::max(1, resources->maxDrawBuffers - (int) q.layoutLocation);
						int dim = t.getOuterArraySize();
						if (dim > maxAllowed)
							dims = "[" + std::to_string(maxAllowed) + "]";
					}
				}
				out << "out " << emitPrecisionQualifier(q.precision) << emitTypeName(t) << " " << name
				    << dims << ";\n";
			}
			else if (q.storage == EvqConst)
			{
				if (!sym->getConstArray().empty())
				{
					int off = 0;
					out << "const " << emitTypeName(t) << " " << name << emitArrayDims(t)
					    << " = " << emitConstValue(t, sym->getConstArray(), off) << ";\n";
				}
				else
				{
					out << emitTypeName(t) << " " << name << emitArrayDims(t) << ";\n";
				}
			}
			else if (q.storage == EvqGlobal)
			{
				out << emitTypeName(t) << " " << name << emitArrayDims(t);
				if (!sym->getConstArray().empty())
				{
					int off = 0;
					out << " = " << emitConstValue(t, sym->getConstArray(), off);
				}
				out << ";\n";
			}
		}
		out << "\n";
	}

	std::string emitFunctionSignature(TIntermAggregate *fn, std::unordered_set<int> *outParamIds)
	{
		std::ostringstream sig;
		std::string fname = stripFunctionSignature(fn->getName());
		if (fname != "main")
			fname = sanitizeEsslName(fname);
		sig << emitTypeName(fn->getType()) << emitArrayDims(fn->getType()) << " " << fname << "(";

		const TIntermSequence &seq = fn->getSequence();
		if (!seq.empty())
		{
			TIntermAggregate *params = seq[0]->getAsAggregate();
			if (params && params->getOp() == EOpParameters)
			{
				const TIntermSequence &pseq = params->getSequence();
				for (size_t i = 0; i < pseq.size(); ++i)
				{
					if (i > 0)
						sig << ", ";
					TIntermSymbol *psym = pseq[i]->getAsSymbolNode();
					if (!psym)
						continue;
					if (outParamIds)
						outParamIds->insert(psym->getId());
					const TType &pt = psym->getType();
					TStorageQualifier pst = pt.getQualifier().storage;
					if (pst == EvqOut)
						sig << "out ";
					else if (pst == EvqInOut)
						sig << "inout ";
					else if (pst == EvqConstReadOnly)
						sig << "const in ";
					sig << emitTypeName(pt) << " " << nameForSymbol(psym) << emitArrayDims(pt);
				}
			}
		}
		sig << ")";
		return sig.str();
	}

	void emitFunction(TIntermAggregate *fn)
	{
		std::unordered_set<int> paramIds;
		std::string sig = emitFunctionSignature(fn, &paramIds);
		out << sig << " {\n";

		const TIntermSequence &seq = fn->getSequence();
		TIntermNode *body = nullptr;
		if (!seq.empty())
		{
			TIntermAggregate *firstAgg = seq[0]->getAsAggregate();
			if (firstAgg && firstAgg->getOp() == EOpParameters)
				body = seq.size() >= 2 ? seq[1] : nullptr;
			else
				body = seq[0];
		}

		if (body)
		{
			LocalCollector lc(globalIds, paramIds);
			body->traverse(&lc);
			for (const TIntermSymbol *lsym : lc.locals)
			{
				const TType &lt = lsym->getType();
				indent(1);
				if (lt.getQualifier().storage == EvqConst && !lsym->getConstArray().empty())
				{
					int off = 0;
					out << "const " << emitTypeName(lt) << " " << nameForSymbol(lsym) << emitArrayDims(lt)
					    << " = " << emitConstValue(lt, lsym->getConstArray(), off) << ";\n";
				}
				else
				{
					out << emitTypeName(lt) << " " << nameForSymbol(lsym) << emitArrayDims(lt) << ";\n";
				}
			}
			emitStmtList(body, 1);
		}
		out << "}\n\n";
	}

	void emitStmtList(TIntermNode *node, int ind)
	{
		if (!node)
			return;
		if (TIntermAggregate *agg = node->getAsAggregate())
		{
			if (agg->getOp() == EOpSequence)
			{
				for (TIntermNode *child : agg->getSequence())
					emitStmt(child, ind);
				return;
			}
		}
		emitStmt(node, ind);
	}

	void emitStmt(TIntermNode *node, int ind)
	{
		if (!node)
			return;

		if (TIntermAggregate *agg = node->getAsAggregate())
		{
			if (agg->getOp() == EOpSequence)
			{
				indent(ind);
				out << "{\n";
				for (TIntermNode *child : agg->getSequence())
					emitStmt(child, ind + 1);
				indent(ind);
				out << "}\n";
				return;
			}
		}

		if (TIntermSelection *sel = node->getAsSelectionNode())
		{
			if (sel->getBasicType() == EbtVoid)
			{
				indent(ind);
				out << "if (";
				emitExpr(sel->getCondition());
				out << ") {\n";
				if (sel->getTrueBlock())
					emitStmtList(sel->getTrueBlock(), ind + 1);
				indent(ind);
				out << "}";
				if (sel->getFalseBlock())
				{
					out << " else {\n";
					emitStmtList(sel->getFalseBlock(), ind + 1);
					indent(ind);
					out << "}";
				}
				out << "\n";
				return;
			}
		}

		if (TIntermLoop *loop = node->getAsLoopNode())
		{
			indent(ind);
			if (loop->testFirst())
			{
				out << "for (; ";
				if (loop->getTest())
					emitExpr(loop->getTest());
				out << "; ";
				if (loop->getTerminal())
					emitExpr(loop->getTerminal());
				out << ") {\n";
				if (loop->getBody())
					emitStmtList(loop->getBody(), ind + 1);
				indent(ind);
				out << "}\n";
			}
			else
			{
				out << "do {\n";
				if (loop->getBody())
					emitStmtList(loop->getBody(), ind + 1);
				if (loop->getTerminal())
				{
					indent(ind + 1);
					emitExpr(loop->getTerminal());
					out << ";\n";
				}
				indent(ind);
				out << "} while (";
				if (loop->getTest())
					emitExpr(loop->getTest());
				else
					out << "false";
				out << ");\n";
			}
			return;
		}

		if (TIntermSwitch *sw = node->getAsSwitchNode())
		{
			indent(ind);
			out << "switch (";
			emitExpr(sw->getCondition());
			out << ") {\n";
			if (sw->getBody())
				emitStmtList(sw->getBody(), ind + 1);
			indent(ind);
			out << "}\n";
			return;
		}

		if (TIntermBranch *br = node->getAsBranchNode())
		{
			indent(ind);
			switch (br->getFlowOp())
			{
			case EOpKill:
				out << "discard;\n";
				return;
			case EOpBreak:
				out << "break;\n";
				return;
			case EOpContinue:
				out << "continue;\n";
				return;
			case EOpReturn:
				out << "return";
				if (br->getExpression())
				{
					out << " ";
					emitExpr(br->getExpression());
				}
				out << ";\n";
				return;
			case EOpCase:
				out << "case ";
				if (br->getExpression())
					emitExpr(br->getExpression());
				out << ":\n";
				return;
			case EOpDefault:
				out << "default:\n";
				return;
			default:
				break;
			}
		}

		/* Expression statement */
		indent(ind);
		emitExpr(node);
		out << ";\n";
	}

	static const char *unaryBuiltinName(TOperator op)
	{
		switch (op)
		{
		case EOpRadians: return "radians";
		case EOpDegrees: return "degrees";
		case EOpSin: return "sin";
		case EOpCos: return "cos";
		case EOpTan: return "tan";
		case EOpAsin: return "asin";
		case EOpAcos: return "acos";
		case EOpAtan: return "atan";
		case EOpSinh: return "sinh";
		case EOpCosh: return "cosh";
		case EOpTanh: return "tanh";
		case EOpAsinh: return "asinh";
		case EOpAcosh: return "acosh";
		case EOpAtanh: return "atanh";
		case EOpExp: return "exp";
		case EOpLog: return "log";
		case EOpExp2: return "exp2";
		case EOpLog2: return "log2";
		case EOpSqrt: return "sqrt";
		case EOpInverseSqrt: return "inversesqrt";
		case EOpAbs: return "abs";
		case EOpSign: return "sign";
		case EOpFloor: return "floor";
		case EOpTrunc: return "trunc";
		case EOpRound: return "round";
		case EOpRoundEven: return "roundEven";
		case EOpCeil: return "ceil";
		case EOpFract: return "fract";
		case EOpIsNan: return "isnan";
		case EOpIsInf: return "isinf";
		case EOpFloatBitsToInt: return "floatBitsToInt";
		case EOpFloatBitsToUint: return "floatBitsToUint";
		case EOpIntBitsToFloat: return "intBitsToFloat";
		case EOpUintBitsToFloat: return "uintBitsToFloat";
		case EOpPackSnorm2x16: return "packSnorm2x16";
		case EOpUnpackSnorm2x16: return "unpackSnorm2x16";
		case EOpPackUnorm2x16: return "packUnorm2x16";
		case EOpUnpackUnorm2x16: return "unpackUnorm2x16";
		case EOpPackHalf2x16: return "packHalf2x16";
		case EOpUnpackHalf2x16: return "unpackHalf2x16";
		case EOpLength: return "length";
		case EOpNormalize: return "normalize";
		case EOpDPdx: return "dFdx";
		case EOpDPdy: return "dFdy";
		case EOpFwidth: return "fwidth";
		case EOpDeterminant: return "determinant";
		case EOpMatrixInverse: return "inverse";
		case EOpTranspose: return "transpose";
		case EOpAny: return "any";
		case EOpAll: return "all";
		case EOpVectorLogicalNot: return "not";
		default: return nullptr;
		}
	}

	static bool isConversionOp(TOperator op)
	{
		return op >= EOpConvInt8ToBool && op <= EOpConvDoubleToFloat;
	}

	static const char *aggregateBuiltinName(TOperator op)
	{
		switch (op)
		{
		case EOpAtan: return "atan";
		case EOpPow: return "pow";
		case EOpMod: return "mod";
		case EOpModf: return "modf";
		case EOpMin: return "min";
		case EOpMax: return "max";
		case EOpClamp: return "clamp";
		case EOpMix: return "mix";
		case EOpStep: return "step";
		case EOpSmoothStep: return "smoothstep";
		case EOpDistance: return "distance";
		case EOpDot: return "dot";
		case EOpCross: return "cross";
		case EOpFaceForward: return "faceforward";
		case EOpReflect: return "reflect";
		case EOpRefract: return "refract";
		case EOpOuterProduct: return "outerProduct";
		case EOpMul: return "matrixCompMult";
		case EOpLessThan: return "lessThan";
		case EOpLessThanEqual: return "lessThanEqual";
		case EOpGreaterThan: return "greaterThan";
		case EOpGreaterThanEqual: return "greaterThanEqual";
		case EOpVectorEqual: return "equal";
		case EOpVectorNotEqual: return "notEqual";
		case EOpTexture: return "texture";
		case EOpTextureProj: return "textureProj";
		case EOpTextureLod: return "textureLod";
		case EOpTextureOffset: return "textureOffset";
		case EOpTextureFetch: return "texelFetch";
		case EOpTextureFetchOffset: return "texelFetchOffset";
		case EOpTextureProjOffset: return "textureProjOffset";
		case EOpTextureLodOffset: return "textureLodOffset";
		case EOpTextureProjLod: return "textureProjLod";
		case EOpTextureProjLodOffset: return "textureProjLodOffset";
		case EOpTextureGrad: return "textureGrad";
		case EOpTextureGradOffset: return "textureGradOffset";
		case EOpTextureProjGrad: return "textureProjGrad";
		case EOpTextureProjGradOffset: return "textureProjGradOffset";
		case EOpTextureQuerySize: return "textureSize";
		default: return nullptr;
		}
	}

	void emitExpr(TIntermNode *node)
	{
		if (!node)
			return;

		if (TIntermSymbol *sym = node->getAsSymbolNode())
		{
			out << nameForSymbol(sym);
			return;
		}

		if (TIntermConstantUnion *cu = node->getAsConstantUnion())
		{
			int off = 0;
			out << emitConstValue(cu->getType(), cu->getConstArray(), off);
			return;
		}

		if (TIntermSelection *sel = node->getAsSelectionNode())
		{
			out << "(";
			emitExpr(sel->getCondition());
			out << " ? ";
			emitExpr(sel->getTrueBlock());
			out << " : ";
			emitExpr(sel->getFalseBlock());
			out << ")";
			return;
		}

		if (TIntermUnary *u = node->getAsUnaryNode())
		{
			TOperator op = u->getOp();
			if (isConversionOp(op) || u->isConstructor())
			{
				out << emitTypeName(u->getType()) << "(";
				emitExpr(u->getOperand());
				out << ")";
				return;
			}
			if (const char *bn = unaryBuiltinName(op))
			{
				out << bn << "(";
				emitExpr(u->getOperand());
				out << ")";
				return;
			}
			switch (op)
			{
			case EOpNegative:
				out << "(-";
				emitExpr(u->getOperand());
				out << ")";
				return;
			case EOpLogicalNot:
				out << "(!";
				emitExpr(u->getOperand());
				out << ")";
				return;
			case EOpBitwiseNot:
				out << "(~";
				emitExpr(u->getOperand());
				out << ")";
				return;
			case EOpPreIncrement:
				out << "(++";
				emitExpr(u->getOperand());
				out << ")";
				return;
			case EOpPreDecrement:
				out << "(--";
				emitExpr(u->getOperand());
				out << ")";
				return;
			case EOpPostIncrement:
				out << "(";
				emitExpr(u->getOperand());
				out << "++)";
				return;
			case EOpPostDecrement:
				out << "(";
				emitExpr(u->getOperand());
				out << "--)";
				return;
			case EOpCopyObject:
				emitExpr(u->getOperand());
				return;
			case EOpArrayLength:
				out << "(";
				emitExpr(u->getOperand());
				out << ").length()";
				return;
			default:
				failed = true;
				failReason = "Unsupported GLSL unary operator " + std::to_string((int)op);
				out << "0";
				return;
			}
		}

		if (TIntermBinary *b = node->getAsBinaryNode())
		{
			TOperator op = b->getOp();
			auto emitPostfixBase = [&](TIntermNode *base)
			{
				bool needParens = true;
				if (base->getAsSymbolNode() != nullptr)
					needParens = false;
				else if (TIntermBinary *bb = base->getAsBinaryNode())
				{
					TOperator bop = bb->getOp();
					if (bop == EOpIndexDirect || bop == EOpIndexIndirect ||
					    bop == EOpIndexDirectStruct || bop == EOpVectorSwizzle)
						needParens = false;
				}
				if (needParens) out << "(";
				emitExpr(base);
				if (needParens) out << ")";
			};
			if (op == EOpVectorSwizzle)
			{
				emitPostfixBase(b->getLeft());
				out << ".";
				static const char swiz[] = {'x', 'y', 'z', 'w'};
				if (TIntermAggregate *sagg = b->getRight()->getAsAggregate())
				{
					for (TIntermNode *idxNode : sagg->getSequence())
					{
						if (TIntermConstantUnion *icu = idxNode->getAsConstantUnion())
						{
							int comp = icu->getConstArray()[0].getIConst();
							if (comp >= 0 && comp < 4)
								out << swiz[comp];
						}
					}
				}
				return;
			}
			if (op == EOpIndexDirect || op == EOpIndexIndirect)
			{
				emitPostfixBase(b->getLeft());
				out << "[";
				emitExpr(b->getRight());
				out << "]";
				return;
			}
			if (op == EOpIndexDirectStruct)
			{
				const TTypeList *members = b->getLeft()->getType().getStruct();
				int idx = b->getRight()->getAsConstantUnion()->getConstArray()[0].getIConst();
				if (members && idx >= 0 && idx < (int)members->size())
				{
					std::string fieldName((*members)[idx].type->getFieldName().c_str());
					if (isBuiltinName(fieldName))
					{
						out << fieldName;
						return;
					}
					emitPostfixBase(b->getLeft());
					out << "." << sanitizeEsslName(fieldName);
				}
				return;
			}
			if (op == EOpMod && b->getType().isFloatingDomain())
			{
				out << "mod(";
				emitExpr(b->getLeft());
				out << ", ";
				emitExpr(b->getRight());
				out << ")";
				return;
			}
			if (op == EOpMul && b->getLeft()->isMatrix() && b->getRight()->isMatrix())
			{
				out << "matrixCompMult(";
				emitExpr(b->getLeft());
				out << ", ";
				emitExpr(b->getRight());
				out << ")";
				return;
			}
			if (b->getType().isVector() && b->getBasicType() == EbtBool)
			{
				const char *vfn = nullptr;
				switch (op)
				{
				case EOpVectorEqual:
				case EOpEqual: vfn = "equal"; break;
				case EOpVectorNotEqual:
				case EOpNotEqual: vfn = "notEqual"; break;
				case EOpLessThan: vfn = "lessThan"; break;
				case EOpGreaterThan: vfn = "greaterThan"; break;
				case EOpLessThanEqual: vfn = "lessThanEqual"; break;
				case EOpGreaterThanEqual: vfn = "greaterThanEqual"; break;
				default: break;
				}
				if (vfn)
				{
					out << vfn << "(";
					emitExpr(b->getLeft());
					out << ", ";
					emitExpr(b->getRight());
					out << ")";
					return;
				}
			}

			const char *binOp = nullptr;
			switch (op)
			{
			case EOpAssign: binOp = " = "; break;
			case EOpAddAssign: binOp = " += "; break;
			case EOpSubAssign: binOp = " -= "; break;
			case EOpMulAssign:
			case EOpVectorTimesMatrixAssign:
			case EOpVectorTimesScalarAssign:
			case EOpMatrixTimesScalarAssign:
			case EOpMatrixTimesMatrixAssign: binOp = " *= "; break;
			case EOpDivAssign: binOp = " /= "; break;
			case EOpModAssign: binOp = " %= "; break;
			case EOpAndAssign: binOp = " &= "; break;
			case EOpInclusiveOrAssign: binOp = " |= "; break;
			case EOpExclusiveOrAssign: binOp = " ^= "; break;
			case EOpLeftShiftAssign: binOp = " <<= "; break;
			case EOpRightShiftAssign: binOp = " >>= "; break;
			case EOpAdd: binOp = " + "; break;
			case EOpSub: binOp = " - "; break;
			case EOpMul:
			case EOpVectorTimesScalar:
			case EOpVectorTimesMatrix:
			case EOpMatrixTimesVector:
			case EOpMatrixTimesScalar:
			case EOpMatrixTimesMatrix: binOp = " * "; break;
			case EOpDiv: binOp = " / "; break;
			case EOpMod: binOp = " % "; break;
			case EOpRightShift: binOp = " >> "; break;
			case EOpLeftShift: binOp = " << "; break;
			case EOpAnd: binOp = " & "; break;
			case EOpInclusiveOr: binOp = " | "; break;
			case EOpExclusiveOr: binOp = " ^ "; break;
			case EOpEqual:
			case EOpVectorEqual: binOp = " == "; break;
			case EOpNotEqual:
			case EOpVectorNotEqual: binOp = " != "; break;
			case EOpLessThan: binOp = " < "; break;
			case EOpGreaterThan: binOp = " > "; break;
			case EOpLessThanEqual: binOp = " <= "; break;
			case EOpGreaterThanEqual: binOp = " >= "; break;
			case EOpLogicalOr: binOp = " || "; break;
			case EOpLogicalXor: binOp = " ^^ "; break;
			case EOpLogicalAnd: binOp = " && "; break;
			case EOpComma: binOp = ", "; break;
			default: break;
			}
			if (binOp)
			{
					out << "(";
					emitExpr(b->getLeft());
					out << binOp;
					emitExpr(b->getRight());
					out << ")";
				return;
			}

			failed = true;
			failReason = "Unsupported GLSL binary operator " + std::to_string((int)op);
			out << "0";
			return;
		}

		if (TIntermAggregate *agg = node->getAsAggregate())
		{
			TOperator op = agg->getOp();
			if (op == EOpFunctionCall)
			{
				std::string fname = stripFunctionSignature(agg->getName());
				if (fname != "main")
					fname = sanitizeEsslName(fname);
				out << fname << "(";
				const TIntermSequence &args = agg->getSequence();
				for (size_t i = 0; i < args.size(); ++i)
				{
					if (i > 0) out << ", ";
					emitExpr(args[i]);
				}
				out << ")";
				return;
			}
			if (agg->isConstructor() || op == EOpConstructStruct)
			{
				out << emitTypeName(agg->getType()) << emitArrayDims(agg->getType()) << "(";
				const TIntermSequence &args = agg->getSequence();
				for (size_t i = 0; i < args.size(); ++i)
				{
					if (i > 0) out << ", ";
					emitExpr(args[i]);
				}
				out << ")";
				return;
			}
			if (op == EOpComma)
			{
				out << "(";
				const TIntermSequence &args = agg->getSequence();
				for (size_t i = 0; i < args.size(); ++i)
				{
					if (i > 0) out << ", ";
					emitExpr(args[i]);
				}
				out << ")";
				return;
			}
			if (const char *bn = aggregateBuiltinName(op))
			{
				out << bn << "(";
				const TIntermSequence &args = agg->getSequence();
				for (size_t i = 0; i < args.size(); ++i)
				{
					if (i > 0) out << ", ";
					emitExpr(args[i]);
				}
				out << ")";
				return;
			}

			failed = true;
			failReason = "Unsupported GLSL aggregate operator " + std::to_string((int)op);
			out << "0";
			return;
		}
	}

	bool emitProgram(TIntermediate *interm)
	{
		if (!interm || !interm->getTreeRoot())
		{
			failed = true;
			failReason = "Empty glslang AST";
			return false;
		}

		TIntermAggregate *root = interm->getTreeRoot()->getAsAggregate();
		if (!root)
		{
			failed = true;
			failReason = "Unexpected glslang AST root";
			return false;
		}

		out << "#version 300 es\n";
		out << "precision highp float;\n";
		out << "precision highp int;\n";
		out << "precision lowp sampler2D;\n";
		out << "precision lowp sampler2DArray;\n";
		out << "precision lowp sampler3D;\n";
		out << "precision lowp samplerCube;\n";
		out << "precision lowp sampler2DShadow;\n";
		out << "precision lowp samplerCubeShadow;\n";
		out << "precision lowp sampler2DArrayShadow;\n\n";

		emitStructs(root);

		std::vector<TIntermAggregate *> functions;
		for (TIntermNode *child : root->getSequence())
		{
			TIntermAggregate *agg = child->getAsAggregate();
			if (!agg)
				continue;
			if (agg->getOp() == EOpLinkerObjects)
				emitLinkerObjects(agg);
			else if (agg->getOp() == EOpFunction)
				functions.push_back(agg);
		}

		/* Forward declare all user functions (except main). */
		for (TIntermAggregate *fn : functions)
		{
			if (stripFunctionSignature(fn->getName()) == "main")
				continue;
			out << emitFunctionSignature(fn, nullptr) << ";\n";
		}
		if (!functions.empty())
			out << "\n";

		for (TIntermAggregate *fn : functions)
			emitFunction(fn);

		return !failed;
	}
};

static bool isIdentStart(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool isIdentChar(char c)
{
	return isIdentStart(c) || (c >= '0' && c <= '9');
}

struct GlslToken
{
	enum Kind
	{
		TOK_RAW,        /* whitespace, comments, non-#define directives, literals */
		TOK_IDENT,
		TOK_PUNCT,
		TOK_DEFINE_HDR, /* `#define NAME` prefix; body tokens follow as normal tokens */
	};
	Kind kind;
	std::string text;
	GlslToken(Kind k, std::string t) : kind(k), text(std::move(t)) {}
};

static std::vector<GlslToken> tokenizeGlsl(const std::string &src)
{
	std::vector<GlslToken> tokens;
	const size_t n = src.size();
	size_t i = 0;
	bool atLineStart = true;

	while (i < n)
	{
		char c = src[i];

		/* Horizontal whitespace */
		if (c == ' ' || c == '\t' || c == '\r')
		{
			size_t start = i;
			while (i < n && (src[i] == ' ' || src[i] == '\t' || src[i] == '\r'))
				++i;
			tokens.push_back({GlslToken::TOK_RAW, src.substr(start, i - start)});
			continue;
		}
		if (c == '\n')
		{
			tokens.push_back({GlslToken::TOK_RAW, "\n"});
			++i;
			atLineStart = true;
			continue;
		}

		/* Line comment */
		if (c == '/' && i + 1 < n && src[i + 1] == '/')
		{
			size_t start = i;
			i += 2;
			while (i < n && src[i] != '\n')
				++i;
			tokens.push_back({GlslToken::TOK_RAW, src.substr(start, i - start)});
			continue;
		}

		/* Block comment */
		if (c == '/' && i + 1 < n && src[i + 1] == '*')
		{
			size_t start = i;
			i += 2;
			while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/'))
			{
				if (src[i] == '\n')
					atLineStart = true;
				++i;
			}
			if (i + 1 < n)
				i += 2;
			else
				i = n;
			tokens.push_back({GlslToken::TOK_RAW, src.substr(start, i - start)});
			continue;
		}

		/* Preprocessor directive at start of line */
		if (c == '#' && atLineStart)
		{
			size_t start = i;
			size_t p = i + 1;
			while (p < n && (src[p] == ' ' || src[p] == '\t'))
				++p;
			size_t kwStart = p;
			while (p < n && isIdentChar(src[p]))
				++p;
			std::string directive = src.substr(kwStart, p - kwStart);

			/* Find end of logical preprocessor line (respecting backslash continuations). */
			size_t lineEnd = i;
			while (lineEnd < n)
			{
				if (src[lineEnd] == '\\' && lineEnd + 1 < n && src[lineEnd + 1] == '\n')
				{
					lineEnd += 2;
					continue;
				}
				if (src[lineEnd] == '\\' && lineEnd + 2 < n && src[lineEnd + 1] == '\r' && src[lineEnd + 2] == '\n')
				{
					lineEnd += 3;
					continue;
				}
				if (src[lineEnd] == '\n')
					break;
				++lineEnd;
			}

			if (directive == "pragma")
			{
				size_t q = p;
				while (q < lineEnd && (src[q] == ' ' || src[q] == '\t'))
					++q;
				if (lineEnd - q >= 8 && src.compare(q, 8, "language") == 0 &&
				    (q + 8 == lineEnd || src[q + 8] == ' ' || src[q + 8] == '\t'))
				{
					/* Strip `#pragma language ...` while preserving newline count. */
					std::string blanks;
					for (size_t k = start; k < lineEnd; ++k)
						if (src[k] == '\n')
							blanks.push_back('\n');
					tokens.push_back({GlslToken::TOK_RAW, blanks});
					i = lineEnd;
					atLineStart = false;
					continue;
				}
			}

			if (directive == "define")
			{
				/* Emit `#define NAME[(args)]` verbatim, then tokenize the body so
				 * macros referencing renamed uniforms / reserved keywords stay consistent.
				 */
				size_t q = p;
				while (q < lineEnd && (src[q] == ' ' || src[q] == '\t'))
					++q;
				while (q < lineEnd && isIdentChar(src[q]))
					++q;
				if (q < lineEnd && src[q] == '(')
				{
					int depth = 1;
					++q;
					while (q < lineEnd && depth > 0)
					{
						if (src[q] == '(') ++depth;
						else if (src[q] == ')') --depth;
						++q;
					}
				}
				tokens.push_back({GlslToken::TOK_DEFINE_HDR, src.substr(start, q - start)});
				i = q;
				atLineStart = false;
				continue;
			}

			tokens.push_back({GlslToken::TOK_RAW, src.substr(start, lineEnd - start)});
			i = lineEnd;
			atLineStart = false;
			continue;
		}

		atLineStart = false;

		if (isIdentStart(c))
		{
			size_t start = i;
			++i;
			while (i < n && isIdentChar(src[i]))
				++i;
			tokens.push_back({GlslToken::TOK_IDENT, src.substr(start, i - start)});
			continue;
		}

		/* Number literal (preserve floats/hex/exponent so suffixes like 1e5 aren't split) */
		if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < n && src[i + 1] >= '0' && src[i + 1] <= '9'))
		{
			size_t start = i;
			while (i < n && (isIdentChar(src[i]) || src[i] == '.'))
			{
				if ((src[i] == 'e' || src[i] == 'E') && i + 1 < n &&
				    (src[i + 1] == '+' || src[i + 1] == '-'))
					i += 2;
				else
					++i;
			}
			tokens.push_back({GlslToken::TOK_RAW, src.substr(start, i - start)});
			continue;
		}

		tokens.push_back({GlslToken::TOK_PUNCT, std::string(1, c)});
		++i;
	}

	return tokens;
}

static size_t nextSigTok(const std::vector<GlslToken> &toks, size_t idx)
{
	while (idx < toks.size() && toks[idx].kind == GlslToken::TOK_RAW)
		++idx;
	return idx;
}

static size_t prevSigTok(const std::vector<GlslToken> &toks, size_t idx)
{
	while (idx > 0)
	{
		--idx;
		if (toks[idx].kind != GlslToken::TOK_RAW)
			return idx;
	}
	return toks.size();
}

static std::string preprocessDesktopGlslForLowering(
	const std::string &source,
	std::unordered_map<std::string, std::string> &uniformGlToOrig)
{
	std::vector<GlslToken> toks = tokenizeGlsl(source);

	/* LÖVE emits `#line 0` or `#line 1` immediately before user shader code.
	 * Keep LÖVE's own preamble verbatim so macros like `#define Texel texture`
	 * are never rewritten even if user code shadows a builtin name.
	 */
	size_t userStart = 0;
	for (size_t i = 0; i < toks.size(); ++i)
	{
		if (toks[i].kind == GlslToken::TOK_RAW &&
		    toks[i].text.compare(0, 5, "#line") == 0)
		{
			userStart = i + 1;
			break;
		}
	}

	/* Pass 1: identify `uniform` / `extern` declarations whose name collides with an
	 * ESSL 3.00 built-in function (e.g. `textureSize`) or ESSL 3.00 reserved keyword
	 * (e.g. `sample`).
	 */
	std::unordered_map<std::string, std::string> uniformOrigToGl;
	auto isQualifierWord = [](const std::string &w) {
		return w == "lowp" || w == "mediump" || w == "highp" ||
		       w == "invariant" || w == "precise" || w == "coherent" ||
		       w == "volatile" || w == "restrict" || w == "readonly" ||
		       w == "writeonly" || w == "const" || w == "LOVE_HIGHP_OR_MEDIUMP";
	};

	for (size_t i = userStart; i < toks.size(); ++i)
	{
		if (toks[i].kind != GlslToken::TOK_IDENT)
			continue;
		if (toks[i].text != "uniform" && toks[i].text != "extern")
			continue;
		size_t prev = prevSigTok(toks, i);
		if (prev < toks.size() && toks[prev].kind == GlslToken::TOK_DEFINE_HDR)
			continue;

		size_t cur = nextSigTok(toks, i + 1);
		while (cur < toks.size())
		{
			if (toks[cur].kind == GlslToken::TOK_IDENT && toks[cur].text == "layout")
			{
				cur = nextSigTok(toks, cur + 1);
				if (cur < toks.size() && toks[cur].kind == GlslToken::TOK_PUNCT && toks[cur].text == "(")
				{
					int depth = 1;
					++cur;
					while (cur < toks.size() && depth > 0)
					{
						if (toks[cur].kind == GlslToken::TOK_PUNCT)
						{
							if (toks[cur].text == "(") ++depth;
							else if (toks[cur].text == ")") --depth;
						}
						++cur;
					}
					cur = nextSigTok(toks, cur);
					continue;
				}
			}
			if (toks[cur].kind == GlslToken::TOK_IDENT && isQualifierWord(toks[cur].text))
			{
				cur = nextSigTok(toks, cur + 1);
				continue;
			}
			break;
		}

		/* Expect type identifier (skip uniform blocks `uniform Name { ... }`). */
		if (cur >= toks.size() || toks[cur].kind != GlslToken::TOK_IDENT)
			continue;
		cur = nextSigTok(toks, cur + 1);
		if (cur < toks.size() && toks[cur].kind == GlslToken::TOK_PUNCT && toks[cur].text == "{")
			continue;
		/* Optional array dimensions on type (e.g. `uniform vec2[4] foo;`). */
		while (cur < toks.size() && toks[cur].kind == GlslToken::TOK_PUNCT && toks[cur].text == "[")
		{
			int depth = 1;
			++cur;
			while (cur < toks.size() && depth > 0)
			{
				if (toks[cur].kind == GlslToken::TOK_PUNCT)
				{
					if (toks[cur].text == "[") ++depth;
					else if (toks[cur].text == "]") --depth;
				}
				++cur;
			}
			cur = nextSigTok(toks, cur);
		}

		/* Parse one or more declarators up to `;`. */
		while (cur < toks.size())
		{
			if (toks[cur].kind != GlslToken::TOK_IDENT)
				break;
			const std::string &uname = toks[cur].text;
			if ((isEssl300BuiltinFunction(uname) || isEssl300ReservedKeyword(uname)) &&
			    !isBuiltinName(uname))
			{
				std::string glName = "retrom_u_" + uname;
				uniformOrigToGl[uname] = glName;
				uniformGlToOrig[glName] = uname;
			}
			/* Skip array brackets and optional initializer to `,` or `;`. */
			int depth = 0;
			++cur;
			while (cur < toks.size())
			{
				if (toks[cur].kind == GlslToken::TOK_PUNCT)
				{
					const std::string &p = toks[cur].text;
					if (p == "(" || p == "[" || p == "{") ++depth;
					else if (p == ")" || p == "]" || p == "}") { if (depth > 0) --depth; }
					else if (depth == 0 && (p == "," || p == ";")) break;
				}
				++cur;
			}
			if (cur < toks.size() && toks[cur].kind == GlslToken::TOK_PUNCT && toks[cur].text == ",")
			{
				cur = nextSigTok(toks, cur + 1);
				continue;
			}
			break;
		}
	}

	/* Pass 2: rewrite tokens (user shader section only). */
	std::string out;
	out.reserve(source.size() + 128);
	bool pendingStructBody = false;
	int structBraceDepth = 0;
	for (size_t i = 0; i < toks.size(); ++i)
	{
		if (i >= userStart && toks[i].kind == GlslToken::TOK_PUNCT)
		{
			if (toks[i].text == "{")
			{
				if (pendingStructBody)
				{
					structBraceDepth = 1;
					pendingStructBody = false;
				}
				else if (structBraceDepth > 0)
				{
					++structBraceDepth;
				}
			}
			else if (toks[i].text == "}")
			{
				if (structBraceDepth > 0)
					--structBraceDepth;
			}
			else if (toks[i].text == ";")
			{
				pendingStructBody = false;
			}
		}

		if (i < userStart || toks[i].kind != GlslToken::TOK_IDENT)
		{
			out += toks[i].text;
			continue;
		}

		const std::string &ident = toks[i].text;
		if (ident == "struct")
			pendingStructBody = true;

		auto uit = uniformOrigToGl.find(ident);
		if (uit != uniformOrigToGl.end() && structBraceDepth == 0)
		{
			size_t prev = prevSigTok(toks, i);
			size_t next = nextSigTok(toks, i + 1);
			bool afterDot = (prev < toks.size() && toks[prev].kind == GlslToken::TOK_PUNCT && toks[prev].text == ".");
			bool isCall = (next < toks.size() && toks[next].kind == GlslToken::TOK_PUNCT && toks[next].text == "(");
			if (!afterDot && (!isEssl300BuiltinFunction(ident) || !isCall))
			{
				out += uit->second;
				continue;
			}
		}

		if (isEssl300ReservedKeyword(ident))
		{
			out += "retrom_kw_";
			out += ident;
			continue;
		}

		out += ident;
	}

	return out;
}

static std::string rewriteVersionForDesktop(const std::string &source, const char *replacementVersionLine)
{
	size_t pos = 0;
	while (pos < source.size() && (source[pos] == ' ' || source[pos] == '\t' || source[pos] == '\r' || source[pos] == '\n'))
		++pos;

	if (source.compare(pos, 8, "#version") == 0)
	{
		size_t eol = source.find('\n', pos);
		if (eol == std::string::npos)
			return std::string(replacementVersionLine) + "\n";
		return std::string(replacementVersionLine) + source.substr(eol);
	}

	return std::string(replacementVersionLine) + "\n" + source;
}

} // namespace

bool retromLowerDesktopGlslToEssl300(
	EShLanguage stage,
	const std::string &source,
	const TBuiltInResource *resources,
	RetromLoweredShader &out,
	std::string &err)
{
	std::unordered_map<std::string, std::string> uniformGlToOrig;
	std::string preprocessed = preprocessDesktopGlslForLowering(source, uniformGlToOrig);
	std::string desktop330 = rewriteVersionForDesktop(preprocessed, "#version 330 core");

	glslang::TShader desktopShader(stage);
	const char *csrc = desktop330.c_str();
	int srclen = static_cast<int>(desktop330.length());
	desktopShader.setStringsWithLengths(&csrc, &srclen, 1);

	bool parsed = desktopShader.parse(resources, 330, ECoreProfile, false, false, EShMsgSuppressWarnings);

	glslang::TShader *activeShader = &desktopShader;
	std::unique_ptr<glslang::TShader> compatShader;
	std::string desktopCompat;

	if (!parsed)
	{
		desktopCompat = rewriteVersionForDesktop(preprocessed, "#version 330 compatibility");
		compatShader.reset(new glslang::TShader(stage));
		const char *csrc2 = desktopCompat.c_str();
		int srclen2 = static_cast<int>(desktopCompat.length());
		compatShader->setStringsWithLengths(&csrc2, &srclen2, 1);
		parsed = compatShader->parse(resources, 330, ECompatibilityProfile, false, false, EShMsgSuppressWarnings);
		if (parsed)
			activeShader = compatShader.get();
	}

	if (!parsed)
	{
		err = std::string(desktopShader.getInfoLog());
		return false;
	}

	RetromGlslEmitter emitter(stage, resources, &uniformGlToOrig);
	if (!emitter.emitProgram(activeShader->getIntermediate()))
	{
		err = emitter.failReason;
		return false;
	}

	out.essl300Source = emitter.out.str();
	out.uniformDefaults = std::move(emitter.uniformDefaults);
	out.uniformRenames = std::move(uniformGlToOrig);
	return true;
}

} // namespace graphics
} // namespace love
