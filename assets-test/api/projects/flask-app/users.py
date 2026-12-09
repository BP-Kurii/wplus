from flask import Blueprint, request

bp = Blueprint("users", __name__, url_prefix="/users")


@bp.get("/")
def list_users():
    page = request.args.get("page", 1, type=int)
    search = request.args.get("q")
    return []


@bp.route("/<int:user_id>", methods=["GET", "PUT"])
def user(user_id):
    if request.method == "PUT":
        data = request.get_json()
        name = data["name"]
        city = data["address"]["city"]
    return {}


@bp.post("/<uuid:user_id>/avatar")
def avatar(user_id):
    image = request.files["image"]
    caption = request.form.get("caption")
    token = request.headers.get("X-Token")
    return {}
