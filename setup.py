from setuptools import setup, find_packages

setup(
    name="bridgeburner",
    version="1.0.0",
    packages=find_packages(),
    include_package_data=True,
    package_data={
        "": ["frontend/**/*"],
    },
    install_requires=[
        "fastapi>=0.104.0",
        "uvicorn[standard]>=0.24.0",
        "Pillow>=10.0.0",
        "rawpy>=0.19.0",
    ],
    entry_points={
        "console_scripts": [
            "bridgeburner=backend.main:main",
        ],
    },
    author="bleavelle",
    description="Photo culling and organization tool - Adobe Bridge alternative",
    url="https://github.com/bleavelle/BridgeBurner",
    classifiers=[
        "Programming Language :: Python :: 3",
        "License :: OSI Approved :: MIT License",
        "Operating System :: OS Independent",
    ],
    python_requires=">=3.10",
)
