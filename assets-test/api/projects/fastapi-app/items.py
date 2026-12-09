from fastapi import APIRouter

router = APIRouter(prefix="/stock")


@router.delete("/{sku}")
def remove(sku: str):
    return {}
