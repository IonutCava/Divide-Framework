/* Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the Software
is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_SGN_EDITOR_COMPONENT_INL_
#define DVD_SGN_EDITOR_COMPONENT_INL_

namespace Divide
{
    template<typename T>
    T* EditorComponentField::getPtr() const
    {
        if ( _dataGetter )
        {
            T* ret = nullptr;
            _dataGetter( ret, _userData );
            return ret;
        }
        return static_cast<T*>(_data);
    }

    template<typename T>
    T EditorComponentField::get() const
    {
        if ( _dataGetter )
        {
            T dataOut = {};
            _dataGetter( &dataOut, _userData );
            return dataOut;
        }

        return *static_cast<T*>(_data);
    }

    template<typename T>
    void EditorComponentField::get( T& dataOut ) const
    {
        if ( _dataGetter )
        {
            _dataGetter( &dataOut, _userData );
        }
        else
        {
            dataOut = *static_cast<T*>(_data);
        }
    }

    template<typename T>
    void EditorComponentField::set( const T& dataIn )
    {
        if ( _readOnly )
        {
            return;
        }

        // When a setter is present it owns backing-store updates (including
        // validation restore). Do not overwrite _data after calling it.
        if ( _dataSetter )
        {
            _dataSetter( &dataIn, _userData );
        }
        else if ( _data != nullptr )
        {
            *static_cast<T*>(_data) = dataIn;
        }
        else
        {
            DIVIDE_UNEXPECTED_CALL();
        }
    }

    inline const char* EditorComponentField::getDisplayName( const U32 index ) const
    {
        if ( _displayNameGetter )
        {
            return _displayNameGetter( index, _userData );
        }
        return "Error: no name getter!";
    }

    inline bool EditorComponentField::supportsByteCount() const noexcept
    {
        return _basicType == PushConstantType::INT ||
               _basicType == PushConstantType::UINT ||
               _basicType == PushConstantType::IVEC2 ||
               _basicType == PushConstantType::IVEC3 ||
               _basicType == PushConstantType::IVEC4 ||
               _basicType == PushConstantType::UVEC2 ||
               _basicType == PushConstantType::UVEC3 ||
               _basicType == PushConstantType::UVEC4 ||
               _basicType == PushConstantType::IMAT2 ||
               _basicType == PushConstantType::IMAT3 ||
               _basicType == PushConstantType::IMAT4 ||
               _basicType == PushConstantType::UMAT2 ||
               _basicType == PushConstantType::UMAT3 ||
               _basicType == PushConstantType::UMAT4;
    }

    inline bool EditorComponentField::isMatrix() const noexcept
    {
        return _basicType == PushConstantType::IMAT2 ||
               _basicType == PushConstantType::IMAT3 ||
               _basicType == PushConstantType::IMAT4 ||
               _basicType == PushConstantType::UMAT2 ||
               _basicType == PushConstantType::UMAT3 ||
               _basicType == PushConstantType::UMAT4 ||
               _basicType == PushConstantType::DMAT2 ||
               _basicType == PushConstantType::DMAT3 ||
               _basicType == PushConstantType::DMAT4 ||
               _basicType == PushConstantType::MAT2 ||
               _basicType == PushConstantType::MAT3 ||
               _basicType == PushConstantType::MAT4;
    }

    namespace detail
    {
        template<bool Signed, typename Fn>
        void DispatchIntSize( const PushConstantSize size, Fn&& fn )
        {
            if constexpr ( Signed )
            {
                switch ( size )
                {
                    case PushConstantSize::QWORD: fn.template operator()<I64>(); break;
                    case PushConstantSize::DWORD: fn.template operator()<I32>(); break;
                    case PushConstantSize::WORD:  fn.template operator()<I16>(); break;
                    case PushConstantSize::BYTE:  fn.template operator()<I8>();  break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();      break;
                }
            }
            else
            {
                switch ( size )
                {
                    case PushConstantSize::QWORD: fn.template operator()<U64>(); break;
                    case PushConstantSize::DWORD: fn.template operator()<U32>(); break;
                    case PushConstantSize::WORD:  fn.template operator()<U16>(); break;
                    case PushConstantSize::BYTE:  fn.template operator()<U8>();  break;
                    case PushConstantSize::COUNT:
                    default:                      DIVIDE_UNEXPECTED_CALL();      break;
                }
            }
        }
    } // namespace detail

    template<typename ScalarVisitor, typename VectorVisitor, typename MatrixVisitor>
    bool EditorComponentField::visitNumericType( ScalarVisitor&& onScalar,
                                                 VectorVisitor&& onVector,
                                                 MatrixVisitor&& onMatrix ) const
    {
        const auto dispatchIntVec = [this, &onVector]<bool Signed, template<typename> typename Vec, size_t N>()
        {
            detail::DispatchIntSize<Signed>( _basicTypeSize, [&onVector]<typename Scalar>()
            {
                onVector.template operator()<Vec<Scalar>, Scalar, N>();
            } );
        };
        const auto dispatchIntMat = [this, &onMatrix]<bool Signed, template<typename> typename Mat, size_t N>()
        {
            detail::DispatchIntSize<Signed>( _basicTypeSize, [&onMatrix]<typename Scalar>()
            {
                onMatrix.template operator()<Mat<Scalar>, Scalar, N>();
            } );
        };

        switch ( _basicType )
        {
            case PushConstantType::INT:    detail::DispatchIntSize<true>( _basicTypeSize, onScalar );  return true;
            case PushConstantType::UINT:   detail::DispatchIntSize<false>( _basicTypeSize, onScalar ); return true;
            case PushConstantType::FLOAT:  onScalar.template operator()<F32>();                        return true;
            case PushConstantType::DOUBLE: onScalar.template operator()<D64>();                        return true;

            case PushConstantType::IVEC2:  dispatchIntVec.template operator()<true,  vec2, 2u>();      return true;
            case PushConstantType::IVEC3:  dispatchIntVec.template operator()<true,  vec3, 3u>();      return true;
            case PushConstantType::IVEC4:  dispatchIntVec.template operator()<true,  vec4, 4u>();      return true;
            case PushConstantType::UVEC2:  dispatchIntVec.template operator()<false, vec2, 2u>();      return true;
            case PushConstantType::UVEC3:  dispatchIntVec.template operator()<false, vec3, 3u>();      return true;
            case PushConstantType::UVEC4:  dispatchIntVec.template operator()<false, vec4, 4u>();      return true;
            case PushConstantType::VEC2:   onVector.template operator()<float2, F32, 2u>();            return true;
            case PushConstantType::VEC3:   onVector.template operator()<float3, F32, 3u>();            return true;
            case PushConstantType::VEC4:   onVector.template operator()<float4, F32, 4u>();            return true;
            case PushConstantType::DVEC2:  onVector.template operator()<vec2<D64>, D64, 2u>();         return true;
            case PushConstantType::DVEC3:  onVector.template operator()<vec3<D64>, D64, 3u>();         return true;
            case PushConstantType::DVEC4:  onVector.template operator()<vec4<D64>, D64, 4u>();         return true;

            case PushConstantType::IMAT2:  dispatchIntMat.template operator()<true,  mat2, 2u>();      return true;
            case PushConstantType::IMAT3:  dispatchIntMat.template operator()<true,  mat3, 3u>();      return true;
            case PushConstantType::IMAT4:  dispatchIntMat.template operator()<true,  mat4, 4u>();      return true;
            case PushConstantType::UMAT2:  dispatchIntMat.template operator()<false, mat2, 2u>();      return true;
            case PushConstantType::UMAT3:  dispatchIntMat.template operator()<false, mat3, 3u>();      return true;
            case PushConstantType::UMAT4:  dispatchIntMat.template operator()<false, mat4, 4u>();      return true;
            case PushConstantType::MAT2:   onMatrix.template operator()<mat2<F32>, F32, 2u>();         return true;
            case PushConstantType::MAT3:   onMatrix.template operator()<mat3<F32>, F32, 3u>();         return true;
            case PushConstantType::MAT4:   onMatrix.template operator()<mat4<F32>, F32, 4u>();         return true;
            case PushConstantType::DMAT2:  onMatrix.template operator()<mat2<D64>, D64, 2u>();         return true;
            case PushConstantType::DMAT3:  onMatrix.template operator()<mat3<D64>, D64, 3u>();         return true;
            case PushConstantType::DMAT4:  onMatrix.template operator()<mat4<D64>, D64, 4u>();         return true;

            default: return false;
        }
    }
} // namespace Divide

#endif //DVD_SGN_EDITOR_COMPONENT_INL_
