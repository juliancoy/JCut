"""Validate a frozen cascade and its exact model artifacts before inference."""
import hashlib,json,math
from pathlib import Path


def load_recipe(path):
    recipe=json.loads(Path(path).read_text())
    if recipe.get('version')!=1:raise ValueError('Unknown recovery recipe version')
    for label in ('echo','bandwidth'):
        strength=recipe[label+'_strength']
        if not isinstance(strength,(float,int)) or not math.isfinite(strength) or not 0<=strength<=1:
            raise ValueError('Invalid reconstruction strength')
        model=recipe['models'][label]
        if set(model['hashes'])!={'.param','.bin','.meta'}:raise ValueError('Incomplete model hashes')
        for suffix,digest in model['hashes'].items():
            if hashlib.sha256(Path(model['prefix']+suffix).read_bytes()).hexdigest()!=digest:
                raise ValueError('Reconstruction model checksum mismatch')
    return recipe
