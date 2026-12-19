/* 
 * Copyright © 2012 Intel Corporation
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library. If not, see <http://www.gnu.org/licenses/>.
 *
 * Author: Benjamin Segovia <benjamin.segovia@intel.com>
 *         Heldge RHodin <alice.rhodin@alice-dsl.net>
 */

/**
 * \file llvm_passes.cpp
 * \author Benjamin Segovia <benjamin.segovia@intel.com>
 * \author Heldge RHodin <alice.rhodin@alice-dsl.net>
 */

/* THIS CODE IS DERIVED FROM GPL LLVM PTX BACKEND. CODE IS HERE:
 * http://sourceforge.net/scm/?type=git&group_id=319085
 * Note that however, the original author, Heldge Rhodin, granted me (Benjamin
 * Segovia) the right to use another license for it (MIT here)
 */

#include "llvm_includes.hpp"

#include "llvm/llvm_gen_backend.hpp"
#include "ir/unit.hpp"
#include "sys/map.hpp"

using namespace llvm;
template class cfg::Update<BasicBlock *>;
namespace gbe
{
  bool isKernelFunction(const llvm::Function &F) {
    bool bKernel = false;
#if LLVM_VERSION_MAJOR * 10 + LLVM_VERSION_MINOR >= 39
    bKernel = F.getMetadata("kernel_arg_name") != NULL;
#else
    const Module *module = F.getParent();
    const Module::NamedMDListType& globalMD = module->getNamedMDList();
    for(auto i = globalMD.begin(); i != globalMD.end(); i++) {
      const NamedMDNode &md = *i;
      if(strcmp(md.getName().data(), "opencl.kernels") != 0) continue;
      uint32_t ops = md.getNumOperands();
      for(uint32_t x = 0; x < ops; x++) {
        MDNode* node = md.getOperand(x);
#if LLVM_VERSION_MAJOR * 10 + LLVM_VERSION_MINOR <= 35
        Value * op = node->getOperand(0);
#else
        Value * op = cast<ValueAsMetadata>(node->getOperand(0))->getValue();
#endif
        if(op == &F) bKernel = true;
      }
    }
#endif
    return bKernel;
  }

  uint32_t getModuleOclVersion(const llvm::Module *M) {
    uint32_t oclVersion = 120;
    NamedMDNode *version = M->getNamedMetadata("opencl.ocl.version");
    if (version == NULL)
      return oclVersion;
    uint32_t ops = version->getNumOperands();
    if(ops > 0) {
      uint32_t major = 0, minor = 0;
      MDNode* node = version->getOperand(0);
#if LLVM_VERSION_MAJOR * 10 + LLVM_VERSION_MINOR >= 36
      major = mdconst::extract<ConstantInt>(node->getOperand(0))->getZExtValue();
      minor = mdconst::extract<ConstantInt>(node->getOperand(1))->getZExtValue();
#else
      major = cast<ConstantInt>(node->getOperand(0))->getZExtValue();
      minor = cast<ConstantInt>(node->getOperand(1))->getZExtValue();
#endif
      oclVersion = major * 100 + minor * 10;
    }
    return oclVersion;
  }

  int32_t getPadding(int32_t offset, int32_t align) {
    return (align - (offset % align)) % align; 
  }

  uint32_t getAlignmentByte(const ir::Unit &unit, Type* Ty)
  {
    switch (Ty->getTypeID()) {
      case Type::VoidTyID: NOT_SUPPORTED;
      case Type::FixedVectorTyID:
      {
        const FixedVectorType* VecTy = cast<FixedVectorType>(Ty);
        uint32_t elemNum = VecTy->getNumElements();
        if (elemNum == 3) elemNum = 4; // OCL spec
        return elemNum * getTypeByteSize(unit, VecTy->getElementType());
      }
      case Type::PointerTyID:
      case Type::IntegerTyID:
      case Type::FloatTyID:
      case Type::DoubleTyID:
      case Type::HalfTyID:
        return getTypeBitSize(unit, Ty)/8;
      case Type::ArrayTyID:
        return getAlignmentByte(unit, cast<ArrayType>(Ty)->getElementType());
      case Type::StructTyID:
      {
        const StructType* StrTy = cast<StructType>(Ty);
        uint32_t maxa = 0;
        for(uint32_t subtype = 0; subtype < StrTy->getNumElements(); subtype++)
        {
          maxa = std::max(getAlignmentByte(unit, StrTy->getElementType(subtype)), maxa);
        }
        return maxa;
      }
      default: NOT_SUPPORTED;
    }
    return 0u;
  }

  uint32_t getTypeBitSize(const ir::Unit &unit, Type* Ty)
  {
    switch (Ty->getTypeID()) {
      case Type::VoidTyID:    NOT_SUPPORTED;
      case Type::PointerTyID: return unit.getPointerSize();
      case Type::IntegerTyID:
      {
        // use S16 to represent SLM bool variables.
        int bitWidth = cast<IntegerType>(Ty)->getBitWidth();
        return (bitWidth == 1) ? 16 : bitWidth;
      }
      case Type::HalfTyID:    return 16;
      case Type::FloatTyID:   return 32;
      case Type::DoubleTyID:  return 64;
      case Type::FixedVectorTyID:
      {
        const FixedVectorType* VecTy = cast<FixedVectorType>(Ty);
        uint32_t numElem = VecTy->getNumElements();
        if(numElem == 3) numElem = 4; // OCL spec
        return numElem * getTypeBitSize(unit, VecTy->getElementType());
      }
      case Type::ArrayTyID:
      {
        const ArrayType* ArrTy = cast<ArrayType>(Ty);
        Type* elementType = ArrTy->getElementType();
        uint32_t size_element = getTypeBitSize(unit, elementType);
        uint32_t size = ArrTy->getNumElements() * size_element;
        uint32_t align = 8 * getAlignmentByte(unit, elementType);
        size += (ArrTy->getNumElements()-1) * getPadding(size_element, align);
        return size;
      }
      case Type::StructTyID:
      {
        const StructType* StrTy = cast<StructType>(Ty);
        uint32_t size = 0;
        for(uint32_t subtype=0; subtype < StrTy->getNumElements(); subtype++)
        {
          Type* elementType = StrTy->getElementType(subtype);
          uint32_t align = 8 * getAlignmentByte(unit, elementType);
          size += getPadding(size, align);
          size += getTypeBitSize(unit, elementType);
        }
        return size;
      }
      default: NOT_SUPPORTED;
    }
    return 0u;
  }

  uint32_t getTypeByteSize(const ir::Unit &unit, Type* Ty)
  {
    uint32_t size_bit = getTypeBitSize(unit, Ty);
    assert((size_bit%8==0) && "no multiple of 8");
    return size_bit/8;
  }

  Type* getEltType(Type* eltTy, uint32_t index) {
    Type *elementType = NULL;
    if (PointerType* ptrType = dyn_cast<PointerType>(eltTy))
      elementType = ptrType->getElementType();
    else if(ArrayType * arrTy = dyn_cast<ArrayType>(eltTy))
      elementType = arrTy->getElementType();
    else if(FixedVectorType * vecTy = dyn_cast<FixedVectorType>(eltTy))
      elementType = vecTy->getElementType();
    else if(StructType * structTy = dyn_cast<StructType>(eltTy))
      elementType = structTy->getTypeAtIndex(index);
    GBE_ASSERT(elementType);
    return elementType;
  }

  int32_t getGEPConstOffset(const ir::Unit &unit, Type *eltTy, int32_t TypeIndex) {
    int32_t offset = 0;
    if (!eltTy->isStructTy()) {
      if (TypeIndex != 0) {
        Type *elementType = getEltType(eltTy);
        uint32_t elementSize = getTypeByteSize(unit, elementType);
        uint32_t align = getAlignmentByte(unit, elementType);
        elementSize += getPadding(elementSize, align);
        offset = elementSize * TypeIndex;
      }
    } else {
      int32_t step = TypeIndex > 0 ? 1 : -1;
      for(int32_t ty_i=0; ty_i != TypeIndex; ty_i += step)
      {
        Type* elementType = getEltType(eltTy, ty_i);
        uint32_t align = getAlignmentByte(unit, elementType);
        offset += getPadding(offset, align * step);
        offset += getTypeByteSize(unit, elementType) * step;
      }

      //add getPaddingding for accessed type
      const uint32_t align = getAlignmentByte(unit, getEltType(eltTy ,TypeIndex));
      offset += getPadding(offset, align * step);
    }
    return offset;
  }

  class GenRemoveGEPPasss : public FunctionPass
  {

   public:
    static char ID;
    GenRemoveGEPPasss(const ir::Unit &unit) :
      FunctionPass(ID),
      unit(unit) {}
    const ir::Unit &unit;
    void getAnalysisUsage(AnalysisUsage &AU) const {
      AU.setPreservesCFG();
    }

#if LLVM_VERSION_MAJOR * 10 + LLVM_VERSION_MINOR >= 40
    virtual StringRef getPassName() const {
#else
    virtual const char *getPassName() const {
#endif
      return "SPIR backend: insert special spir instructions";
    }

    bool simplifyGEPInstructions(GetElementPtrInst* GEPInst);

    virtual bool runOnFunction(Function &F)
    {
      bool changedAnyBlock = false;
        for (BasicBlock &BB : F) {
      iplist<Instruction>::iterator I = BB.getInstList().begin();
      for (auto nextI = I, E = --BB.getInstList().end(); I != E; I = nextI) {
        iplist<Instruction>::iterator I = nextI++;
        if(GetElementPtrInst* gep = dyn_cast<GetElementPtrInst>(&*I))
          changedAnyBlock = (simplifyGEPInstructions(gep) | changedAnyBlock);
      }
        }
      return changedAnyBlock;
    }
  };

  char GenRemoveGEPPasss::ID = 0;

  bool GenRemoveGEPPasss::simplifyGEPInstructions(GetElementPtrInst* GEPInst)
  {
    const uint32_t ptrSize = unit.getPointerSize();
    Value* parentPointer = GEPInst->getOperand(0);
    Type* eltTy = parentPointer ? parentPointer->getType() : NULL;
    if(!eltTy)
      return false;

    Value* currentAddrInst = 
      new PtrToIntInst(parentPointer, IntegerType::get(GEPInst->getContext(), ptrSize), "", GEPInst);

    int32_t constantOffset = 0;

    for(uint32_t op=1; op<GEPInst->getNumOperands(); ++op)
    {
      int32_t TypeIndex;
      ConstantInt* ConstOP = dyn_cast<ConstantInt>(GEPInst->getOperand(op));
      if (ConstOP != NULL) {
        TypeIndex = ConstOP->getZExtValue();
        constantOffset += getGEPConstOffset(unit, eltTy, TypeIndex);
      }
      else {
        // we only have array/vectors here, 
        // therefore all elements have the same size
        TypeIndex = 0;

        Type* elementType = getEltType(eltTy);

        uint32_t size = getTypeByteSize(unit, elementType);

        //add padding
        uint32_t align = getAlignmentByte(unit, elementType);
        size += getPadding(size, align);


        Value *operand = GEPInst->getOperand(op); 

        if(!operand)
          continue;
#if 0
        //HACK TODO: Inserted by type replacement.. this code could break something????
        if(getTypeByteSize(unit, operand->getType())>4)
        {
          GBE_ASSERTM(false, "CHECK IT");
          operand->dump();

          //previous instruction is sext or zext instr. ignore it
          CastInst *cast = dyn_cast<CastInst>(operand);
          if(cast && (isa<ZExtInst>(operand) || isa<SExtInst>(operand)))
          {
            //hope that CastInst is a s/zext
            operand = cast->getOperand(0);
          }
          else
          {
            //trunctate
            operand = 
              new TruncInst(operand, 
                  IntegerType::get(GEPInst->getContext(), 
                    ptrSize), 
                  "", GEPInst);
          }
        }
#endif
        Value* tmpOffset = operand;
        if (size != 1) {
          if (isPowerOf<2>(size)) {
            Constant* shiftAmnt =
              ConstantInt::get(IntegerType::get(GEPInst->getContext(), ptrSize), logi2(size));
            tmpOffset = BinaryOperator::Create(Instruction::Shl, operand, shiftAmnt,
                                           "", GEPInst);
          } else{
            Constant* sizeConst =
              ConstantInt::get(IntegerType::get(GEPInst->getContext(), ptrSize), size);
            tmpOffset = BinaryOperator::Create(Instruction::Mul, sizeConst, operand,
                                           "", GEPInst);
          }
        }
        currentAddrInst = 
          BinaryOperator::Create(Instruction::Add, currentAddrInst, tmpOffset,
              "", GEPInst);
      }

      //step down in type hirachy
      eltTy = getEltType(eltTy, TypeIndex);
    }

    //insert addition of new offset before GEPInst when it is not zero
    if (constantOffset != 0) {
      Constant* newConstOffset =
        ConstantInt::get(IntegerType::get(GEPInst->getContext(),
              ptrSize),
            constantOffset);
      currentAddrInst =
        BinaryOperator::Create(Instruction::Add, currentAddrInst,
            newConstOffset, "", GEPInst);
    }

    //convert offset to ptr type (nop)
    IntToPtrInst* intToPtrInst = 
      new IntToPtrInst(currentAddrInst,GEPInst->getType(),"", GEPInst);

    //replace uses of the GEP instruction with the newly calculated pointer
    GEPInst->replaceAllUsesWith(intToPtrInst);
    GEPInst->dropAllReferences();
    GEPInst->eraseFromParent();

    return true;
  }

  FunctionPass *createRemoveGEPPass(const ir::Unit &unit) {
    return new GenRemoveGEPPasss(unit);
  }

  /* LLVM >= 8 emits `fneg` as a UnaryOperator and LLVM >= 10 may emit
   * `freeze`; neither the scalarizer nor the Gen writer knows them, and in
   * release builds the NOT_SUPPORTED assert is compiled out, leaving a
   * dangling register. Rewrite them into forms the backend handles:
   *   fneg x   -> fsub -0.0, x   (bit-identical: flips only the sign bit)
   *   freeze x -> x
   * InstCombine canonicalizes fsub -0.0 back to fneg, so this must run after
   * the last InstCombine and before each Scalarize pass. */
  class LowerUnaryOps : public FunctionPass {
    /* Integer intrinsics InstCombine forms from idioms since LLVM 12 */
    /* Bit counts: the Gen writer handles ctpop/ctlz/cttz only on scalar
     * i32 (ctpop maps to CBIT, which always yields u32). Since LLVM 12 the
     * optimizer forms them from plain loops (e.g. a log2 while-loop), at any
     * width and on vectors, so reduce everything else to scalar i32 calls. */
    static Value *bitCount32(IRBuilder<> &B, Intrinsic::ID id, Value *x32) {
      Module *M = B.GetInsertBlock()->getModule();
      Function *F = Intrinsic::getDeclaration(M, id, {B.getInt32Ty()});
      if (id == Intrinsic::ctpop) return B.CreateCall(F, {x32});
      return B.CreateCall(F, {x32, B.getFalse()});  // defined for 0: 32
    }
    static Value *bitCountScalar(IRBuilder<> &B, Intrinsic::ID id, Value *x) {
      Type *Ty = x->getType();
      unsigned w = Ty->getIntegerBitWidth();
      if (w == 64) {
        Value *lo = B.CreateTrunc(x, B.getInt32Ty());
        Value *hi = B.CreateTrunc(B.CreateLShr(x, 32), B.getInt32Ty());
        Value *r;
        if (id == Intrinsic::ctpop)
          r = B.CreateAdd(bitCount32(B, id, lo), bitCount32(B, id, hi));
        else {
          // ctlz: hi != 0 ? ctlz(hi) : 32 + ctlz(lo); cttz mirrored
          bool lz = id == Intrinsic::ctlz;
          Value *first = lz ? hi : lo, *second = lz ? lo : hi;
          r = B.CreateSelect(B.CreateICmpNE(first, B.getInt32(0)),
                             bitCount32(B, id, first),
                             B.CreateAdd(B.getInt32(32), bitCount32(B, id, second)));
        }
        return B.CreateZExt(r, Ty);
      }
      if (w == 32) return bitCount32(B, id, x);
      // Narrow: count on the zero-extended value. ctlz over-counts the
      // 32-w leading zeros; cttz of a zero input must give w, not 32.
      Value *x32 = B.CreateZExt(x, B.getInt32Ty());
      Value *r;
      if (id == Intrinsic::ctlz)
        r = B.CreateSub(bitCount32(B, id, x32), B.getInt32(32 - w));
      else if (id == Intrinsic::cttz)
        r = bitCount32(B, id, B.CreateOr(x32, B.getInt32(1u << w)));
      else
        r = bitCount32(B, id, x32);
      return B.CreateTrunc(r, Ty);
    }
    static Value *lowerBitCount(IntrinsicInst *II) {
      IRBuilder<> B(II);
      Value *x = II->getArgOperand(0);
      Intrinsic::ID id = II->getIntrinsicID();
      auto *VTy = dyn_cast<FixedVectorType>(x->getType());
      if (!VTy) return bitCountScalar(B, id, x);
      Value *res = UndefValue::get(VTy);
      for (unsigned i = 0; i < VTy->getNumElements(); ++i)
        res = B.CreateInsertElement(res,
                bitCountScalar(B, id, B.CreateExtractElement(x, i)), i);
      return res;
    }
    static bool needsBitCountLowering(IntrinsicInst *II) {
      Type *Ty = II->getArgOperand(0)->getType();
      unsigned w = Ty->getScalarSizeInBits();
      // i128 (OpenCL's reserved `long long`) has no Gen lowering at all:
      // leave it for the Gen writer to report as unsupported.
      if (w > 64) return false;
      if (Ty->isVectorTy()) return true;
      // scalar i32 ctpop/ctlz/cttz and i8/i16 ctlz/cttz are native
      if (II->getIntrinsicID() == Intrinsic::ctpop) return w != 32;
      return w == 64;
    }
    static Value *lowerIntrinsic(IntrinsicInst *II) {
      switch (II->getIntrinsicID()) {
        case Intrinsic::ctpop: case Intrinsic::ctlz: case Intrinsic::cttz:
          return lowerBitCount(II);
        default: break;
      }
      IRBuilder<> B(II);
      Value *a = II->getArgOperand(0);
      Value *b = II->arg_size() > 1 ? II->getArgOperand(1) : nullptr;
      switch (II->getIntrinsicID()) {
        case Intrinsic::abs:
          return B.CreateSelect(B.CreateICmpSLT(a, Constant::getNullValue(a->getType())),
                                B.CreateNeg(a), a);
        case Intrinsic::smin: return B.CreateSelect(B.CreateICmpSLT(a, b), a, b);
        case Intrinsic::smax: return B.CreateSelect(B.CreateICmpSGT(a, b), a, b);
        case Intrinsic::umin: return B.CreateSelect(B.CreateICmpULT(a, b), a, b);
        case Intrinsic::umax: return B.CreateSelect(B.CreateICmpUGT(a, b), a, b);
        case Intrinsic::fshl:
        case Intrinsic::fshr: {
          Type *Ty = a->getType();
          Value *c = II->getArgOperand(2);
          unsigned w = Ty->getScalarSizeInBits();
          Value *W = ConstantInt::get(Ty, w);
          Value *sh = B.CreateURem(c, W);
          Value *inv = B.CreateSub(W, sh);
          bool left = II->getIntrinsicID() == Intrinsic::fshl;
          Value *hi = B.CreateShl(a, left ? sh : inv);
          Value *lo = B.CreateLShr(b, left ? inv : sh);
          Value *isZero = B.CreateICmpEQ(sh, Constant::getNullValue(Ty));
          return B.CreateSelect(isZero, left ? a : b, B.CreateOr(hi, lo));
        }
        case Intrinsic::copysign: {
          // (|a| bits) | (sign bit of b)
          Type *FTy = a->getType();
          Type *ITy = FTy->isVectorTy()
            ? (Type*)FixedVectorType::get(B.getIntNTy(FTy->getScalarSizeInBits()),
                                          cast<FixedVectorType>(FTy)->getNumElements())
            : (Type*)B.getIntNTy(FTy->getScalarSizeInBits());
          APInt sign = APInt::getSignMask(FTy->getScalarSizeInBits());
          Value *mag = B.CreateAnd(B.CreateBitCast(a, ITy), ConstantInt::get(ITy, ~sign));
          Value *sgn = B.CreateAnd(B.CreateBitCast(b, ITy), ConstantInt::get(ITy, sign));
          return B.CreateBitCast(B.CreateOr(mag, sgn), FTy);
        }
        case Intrinsic::minnum:
        case Intrinsic::maxnum: {
          // IEEE minNum/maxNum: if one operand is NaN, return the other.
          bool isMin = II->getIntrinsicID() == Intrinsic::minnum;
          Value *pick = B.CreateSelect(isMin ? B.CreateFCmpOLT(a, b) : B.CreateFCmpOGT(a, b), a, b);
          return B.CreateSelect(B.CreateFCmpUNO(b, b), a, pick);
        }
        default: return II;
      }
    }
  public:
    static char ID;
    LowerUnaryOps() : FunctionPass(ID) {}
    virtual bool runOnFunction(Function &F) {
      SmallVector<Instruction*, 16> worklist;
      for (auto &BB : F)
        for (auto &I : BB) {
          if (I.getOpcode() == Instruction::FNeg) worklist.push_back(&I);
          else if (IntrinsicInst *II = dyn_cast<IntrinsicInst>(&I)) {
            switch (II->getIntrinsicID()) {
              case Intrinsic::abs:
              case Intrinsic::smin: case Intrinsic::smax:
              case Intrinsic::umin: case Intrinsic::umax:
              case Intrinsic::fshl: case Intrinsic::fshr:
              case Intrinsic::copysign:
              case Intrinsic::minnum: case Intrinsic::maxnum:
                worklist.push_back(&I); break;
              case Intrinsic::ctpop: case Intrinsic::ctlz: case Intrinsic::cttz:
                if (needsBitCountLowering(II)) worklist.push_back(&I);
                break;
              default: break;
            }
          }
#if LLVM_VERSION_MAJOR >= 10
          else if (isa<FreezeInst>(I)) worklist.push_back(&I);
#endif
        }
      for (Instruction *I : worklist) {
        Value *repl;
        if (IntrinsicInst *II = dyn_cast<IntrinsicInst>(I)) {
          repl = lowerIntrinsic(II);
        } else if (I->getOpcode() == Instruction::FNeg) {
          Value *src = I->getOperand(0);
          repl = BinaryOperator::Create(Instruction::FSub,
                   ConstantFP::getNegativeZero(src->getType()), src, "", I);
          cast<Instruction>(repl)->copyFastMathFlags(I);
          repl->takeName(I);
        } else
          repl = I->getOperand(0);
        I->replaceAllUsesWith(repl);
        I->eraseFromParent();
      }
      return !worklist.empty();
    }
  };
  char LowerUnaryOps::ID = 0;
  FunctionPass *createLowerUnaryOpsPass() { return new LowerUnaryOps(); }
} /* namespace gbe */

