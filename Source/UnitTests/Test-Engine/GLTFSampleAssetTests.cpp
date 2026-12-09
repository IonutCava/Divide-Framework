// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"

namespace Divide
{
    namespace
    {
        constexpr std::string_view g_sampleModelPrefix = "glTF-Sample-Assets/Models/";

        [[nodiscard]] ResourcePath SampleRoot()
        {
            return ResourcePath{ "assets" } / "models" / "glTF-Sample-Assets";
        }

        [[nodiscard]] ResourcePath SceneNodeDirectory()
        {
            return ResourcePath{ "Projects" } / "Rendering Experiments" / "Scenes" / "TestGLTF" / "nodes";
        }

        /// Every value between the given opening and closing markers, in file order
        [[nodiscard]] vector<string> ValuesBetween( const string& text, const std::string_view open, const std::string_view close )
        {
            vector<string> values;
            size_t cursor = 0u;
            while ( true )
            {
                const size_t start = text.find( open.data(), cursor, open.size() );
                if ( start == string::npos )
                {
                    break;
                }
                const size_t valueStart = start + open.size();
                const size_t end = text.find( close.data(), valueStart, close.size() );
                if ( end == string::npos )
                {
                    break;
                }
                values.emplace_back( text.substr( valueStart, end - valueStart ) );
                cursor = end + close.size();
            }
            return values;
        }

        /// The model paths the TestGLTF scene loads from the sample tree
        [[nodiscard]] vector<string> SceneSampleModels()
        {
            vector<ResourcePath> nodeFiles;
            REQUIRE( getFilesInDirectory( SceneNodeDirectory(), nodeFiles ) );

            vector<string> models;
            for ( const ResourcePath& nodeFile : nodeFiles )
            {
                string content;
                REQUIRE( readFile( SceneNodeDirectory(), nodeFile.string(), FileType::TEXT, content ) == FileError::NONE );
                for ( string& model : ValuesBetween( content, "<model>", "</model>" ) )
                {
                    if ( model.starts_with( g_sampleModelPrefix.data() ) )
                    {
                        models.emplace_back( MOV( model ) );
                    }
                }
            }
            return models;
        }
    }

    TEST_CASE( "Every glTF sample model is licensed and shown by the TestGLTF scene", "[gltf_samples]" )
    {
        const ResourcePath modelsRoot = SampleRoot() / "Models";
        const ResourcePath licenceRoot = SampleRoot() / "LICENSES";

        vector<ResourcePath> modelFolders;
        REQUIRE( getAllDirectoriesInDirectory( modelsRoot, modelFolders ) );
        REQUIRE_FALSE( modelFolders.empty() );

        const vector<string> sceneModels = SceneSampleModels();

        for ( const ResourcePath& modelFolder : modelFolders )
        {
            const string modelName = modelFolder.string();
            INFO( "Sample model: " << modelName.c_str() );
            const ResourcePath modelRoot = modelsRoot / modelName;

            string licence;
            const bool hasLicence = readFile( modelRoot, "LICENSE.md", FileType::TEXT, licence ) == FileError::NONE;
            CHECK( hasLicence );
            for ( const string& licenceFile : ValuesBetween( licence, "(../../LICENSES/", ")" ) )
            {
                INFO( "Licence text: " << licenceFile.c_str() );
                CHECK( fileExists( licenceRoot, licenceFile ) );
            }

            // One variant per model: a model stored twice would be loaded and shown twice.
            vector<string> modelFiles;
            for ( const char* variant : { "glTF", "glTF-Binary" } )
            {
                vector<ResourcePath> files;
                if ( !pathExists( modelRoot / variant ) || !getFilesInDirectory( modelRoot / variant, files ) )
                {
                    continue;
                }
                for ( const ResourcePath& file : files )
                {
                    if ( hasExtension( file, "gltf" ) || hasExtension( file, "glb" ) )
                    {
                        modelFiles.emplace_back( Util::StringFormat( "{}{}/{}/{}", g_sampleModelPrefix, modelName, variant, file.string() ) );
                    }
                }
            }
            REQUIRE( modelFiles.size() == 1u );
            CHECK( eastl::find( sceneModels.begin(), sceneModels.end(), modelFiles.front() ) != sceneModels.end() );
        }
    }

    TEST_CASE( "The TestGLTF scene only references sample models that exist", "[gltf_samples]" )
    {
        const vector<string> sceneModels = SceneSampleModels();
        REQUIRE_FALSE( sceneModels.empty() );

        for ( const string& model : sceneModels )
        {
            INFO( "Scene model: " << model.c_str() );
            CHECK( fileExists( ResourcePath{ "assets" } / "models" / model ) );
        }
    }
}
