def can_build(env, platform):
    # The csg module compiles Manifold, which this one calls.
    env.module_add_dependencies("closed_mesh", ["csg"])
    return not env["disable_3d"]


def configure(env):
    pass


def get_doc_classes():
    return [
        "ClosedMesh",
        "ClosedMeshField",
        "GranuleBody",
        "GranuleMaterial",
    ]


def get_doc_path():
    return "doc_classes"
