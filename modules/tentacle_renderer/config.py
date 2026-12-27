def can_build(env, platform):
    # It draws with RenderingDevice, which the web platform does not have.
    return env["rendering_device"]


def configure(env):
    pass


def get_doc_classes():
    return [
        "TentacleCluster",
        "TentacleRenderer",
    ]


def get_doc_path():
    return "doc_classes"
