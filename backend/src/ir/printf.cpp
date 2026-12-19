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
 */

/**
 * \file printf.cpp
 *
 */

#include <stdarg.h>
#include "printf.hpp"
#include "ir/unit.hpp"

namespace gbe
{
  namespace ir
  {

    pthread_mutex_t PrintfSet::lock = PTHREAD_MUTEX_INITIALIZER;

    static void generatePrintfFmtString(PrintfState& state, std::string& str)
    {
      char num_str[16];
      str = "%";

      if (state.left_justified) {
        str += "-";
      }

      if (state.sign_symbol == 1) {
        str += "+";
      } else if (state.sign_symbol == 2) {
        str += " ";
      }

      if (state.alter_form) {
        str += "#";
      }

      if (state.zero_padding) {
        str += "0";
      }

      if (state.min_width >= 0) {
        snprintf(num_str, 16, "%d", state.min_width);
        str += num_str;
      }

      if (state.precision >= 0) {
        str += ".";
        snprintf(num_str, 16, "%d", state.precision);
        str += num_str;
      }

      switch (state.length_modifier) {
        case PRINTF_LM_HH:
          str += "hh";
          break;
        case PRINTF_LM_H:
          str += "h";
          break;
        case PRINTF_LM_L:
          str += "l";
          break;
        case PRINTF_LM_HL:
          str += "";
          break;
        default:
          assert(state.length_modifier == PRINTF_LM_NONE);
      }
    }

#define PRINT_SOMETHING(target_ty, conv)  do {                          \
      if (!vec_i)                                                       \
        pf_str = pf_str + std::string(#conv);                           \
      printf(pf_str.c_str(), log.getData<target_ty>());                 \
    } while (0)

    static void printOutOneStatement(PrintfSet::PrintfFmt& fmt, PrintfLog& log)
    {
      std::string pf_str = "";
      for (auto& slot : fmt) {
        if (slot.type == PRINTF_SLOT_TYPE_STRING) {
          printf("%s", slot.str.c_str());
          continue;
        }
        assert(slot.type == PRINTF_SLOT_TYPE_STATE);

        generatePrintfFmtString(slot.state, pf_str);

        int vec_num;
        vec_num = slot.state.vector_n > 0 ? slot.state.vector_n : 1;

        for (int vec_i = 0; vec_i < vec_num; vec_i++) {
          if (vec_i)
            printf(",");

          switch (slot.state.conversion_specifier) {
            case PRINTF_CONVERSION_D:
            case PRINTF_CONVERSION_I:
              if (slot.state.length_modifier == PRINTF_LM_L)
                PRINT_SOMETHING(uint64_t, d);
              else
                PRINT_SOMETHING(int, d);
              break;

            case PRINTF_CONVERSION_O:
              if (slot.state.length_modifier == PRINTF_LM_L)
                PRINT_SOMETHING(uint64_t, o);
              else
                PRINT_SOMETHING(int, o);
              break;
            case PRINTF_CONVERSION_U:
              if (slot.state.length_modifier == PRINTF_LM_L)
                PRINT_SOMETHING(uint64_t, u);
              else
                PRINT_SOMETHING(int, u);
              break;
            case PRINTF_CONVERSION_X:
              if (slot.state.length_modifier == PRINTF_LM_L)
                PRINT_SOMETHING(uint64_t, X);
              else
                PRINT_SOMETHING(int, X);
              break;
            case PRINTF_CONVERSION_x:
              if (slot.state.length_modifier == PRINTF_LM_L)
                PRINT_SOMETHING(uint64_t, x);
              else
                PRINT_SOMETHING(int, x);
              break;

            case PRINTF_CONVERSION_C:
              PRINT_SOMETHING(char, c);
              break;

            case PRINTF_CONVERSION_F:
              PRINT_SOMETHING(float, F);
              break;
            case PRINTF_CONVERSION_f:
              PRINT_SOMETHING(float, f);
              break;
            case PRINTF_CONVERSION_E:
              PRINT_SOMETHING(float, E);
              break;
            case PRINTF_CONVERSION_e:
              PRINT_SOMETHING(float, e);
              break;
            case PRINTF_CONVERSION_G:
              PRINT_SOMETHING(float, G);
              break;
            case PRINTF_CONVERSION_g:
              PRINT_SOMETHING(float, g);
              break;
            case PRINTF_CONVERSION_A:
              PRINT_SOMETHING(float, A);
              break;
            case PRINTF_CONVERSION_a:
              PRINT_SOMETHING(float, a);
              break;
            case PRINTF_CONVERSION_P:
              PRINT_SOMETHING(int, p);
              break;

            case PRINTF_CONVERSION_S:
              pf_str = pf_str + "s";
              printf(pf_str.c_str(), slot.state.str.c_str());
              break;

            default:
              assert(0);
              return;
          }
        }

      }
    }

    void PrintfSet::outputPrintf(void* buf_addr)
    {
      LockOutput lock;
      uint32_t totalSZ = ((uint32_t *)buf_addr)[0];
      char* p = (char*)buf_addr + sizeof(uint32_t);

      for (uint32_t parsed = 4; parsed < totalSZ; ) {
        PrintfLog log(p);
        GBE_ASSERT(fmts.find(log.statementNum) != fmts.end());
        printOutOneStatement(fmts[log.statementNum], log);
        parsed += log.size;
        p += log.size;
      }
    }

#define OUT_UPDATE_SZ(elt) SERIALIZE_OUT(elt, outs, ret_size)
#define IN_UPDATE_SZ(elt) DESERIALIZE_IN(elt, ins, total_size)

    static void outString(std::ostream& outs, const std::string& str, uint32_t& ret_size) {
      uint32_t len = str.size();
      OUT_UPDATE_SZ(len);
      outs.write(str.data(), len);
      ret_size += len;
    }

    static bool inString(std::istream& ins, std::string& str, uint32_t& total_size) {
      uint32_t len = 0;
      IN_UPDATE_SZ(len);
      if (!ins || len > (1u << 24)) return false;
      str.resize(len);
      if (len) ins.read(&str[0], len);
      total_size += len;
      return (bool)ins;
    }

    uint32_t PrintfSet::serializeToBin(std::ostream& outs) {
      uint32_t ret_size = 0;
      OUT_UPDATE_SZ(magic_begin);
      OUT_UPDATE_SZ(btiBuf);
      uint32_t fmt_num = fmts.size();
      OUT_UPDATE_SZ(fmt_num);
      for (auto& f : fmts) {
        OUT_UPDATE_SZ(f.first);
        uint32_t slot_num = f.second.size();
        OUT_UPDATE_SZ(slot_num);
        for (auto& slot : f.second) {
          OUT_UPDATE_SZ(slot.type);
          if (slot.type == PRINTF_SLOT_TYPE_STRING) {
            outString(outs, slot.str, ret_size);
          } else if (slot.type == PRINTF_SLOT_TYPE_STATE) {
            const PrintfState& st = slot.state;
            OUT_UPDATE_SZ(st.left_justified);
            OUT_UPDATE_SZ(st.sign_symbol);
            OUT_UPDATE_SZ(st.alter_form);
            OUT_UPDATE_SZ(st.zero_padding);
            OUT_UPDATE_SZ(st.vector_n);
            OUT_UPDATE_SZ(st.min_width);
            OUT_UPDATE_SZ(st.precision);
            OUT_UPDATE_SZ(st.length_modifier);
            OUT_UPDATE_SZ(st.conversion_specifier);
            OUT_UPDATE_SZ(st.out_buf_sizeof_offset);
            outString(outs, st.str, ret_size);
          }
        }
      }
      OUT_UPDATE_SZ(magic_end);
      OUT_UPDATE_SZ(ret_size);
      return ret_size;
    }

    uint32_t PrintfSet::deserializeFromBin(std::istream& ins) {
      uint32_t total_size = 0;
      uint32_t magic = 0;
      IN_UPDATE_SZ(magic);
      if (magic != magic_begin)
        return 0;
      IN_UPDATE_SZ(btiBuf);
      uint32_t fmt_num = 0;
      IN_UPDATE_SZ(fmt_num);
      if (!ins || fmt_num > (1u << 20))
        return 0;
      for (uint32_t i = 0; i < fmt_num; i++) {
        uint32_t key = 0, slot_num = 0;
        IN_UPDATE_SZ(key);
        IN_UPDATE_SZ(slot_num);
        if (!ins || slot_num > (1u << 20))
          return 0;
        PrintfFmt fmt;
        for (uint32_t j = 0; j < slot_num; j++) {
          PrintfSlot slot;
          IN_UPDATE_SZ(slot.type);
          if (slot.type == PRINTF_SLOT_TYPE_STRING) {
            if (!inString(ins, slot.str, total_size)) return 0;
          } else if (slot.type == PRINTF_SLOT_TYPE_STATE) {
            PrintfState& st = slot.state;
            IN_UPDATE_SZ(st.left_justified);
            IN_UPDATE_SZ(st.sign_symbol);
            IN_UPDATE_SZ(st.alter_form);
            IN_UPDATE_SZ(st.zero_padding);
            IN_UPDATE_SZ(st.vector_n);
            IN_UPDATE_SZ(st.min_width);
            IN_UPDATE_SZ(st.precision);
            IN_UPDATE_SZ(st.length_modifier);
            IN_UPDATE_SZ(st.conversion_specifier);
            IN_UPDATE_SZ(st.out_buf_sizeof_offset);
            if (!inString(ins, st.str, total_size)) return 0;
          } else if (slot.type != PRINTF_SLOT_TYPE_NONE) {
            return 0;
          }
          fmt.push_back(slot);
        }
        if (fmts.find(key) != fmts.end())
          return 0;
        fmts.insert(std::make_pair(key, fmt));
      }
      IN_UPDATE_SZ(magic);
      if (magic != magic_end)
        return 0;
      uint32_t total_bytes = 0;
      IN_UPDATE_SZ(total_bytes);
      if (!ins || total_bytes + sizeof(total_size) != total_size)
        return 0;
      return total_size;
    }

#undef OUT_UPDATE_SZ
#undef IN_UPDATE_SZ

  } /* namespace ir */
} /* namespace gbe */

